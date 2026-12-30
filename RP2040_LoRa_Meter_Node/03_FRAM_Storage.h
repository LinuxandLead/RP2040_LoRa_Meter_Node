// ============================================================================
// ZÁLOŽKA 03: CIRKULAČNÁ FRAM MB85RC256V — RADIOLIB CALLBACKS + MONOTÓNNY SEQ
// ============================================================================
#define FRAM_TOTAL_BYTES 32768
#define FRAM_SLOT_SIZE 512
#define FRAM_PERSIST_SLOT 63  // Posledný slot (#63, addr 32256) vyhradený pre Persistence
#define FRAM_RING_SLOTS 63    // Sloty #0 až #62 (63 slotov) pre kruhový buffer relácie
#define FRAM_MAGIC 0xA5

struct __attribute__((packed)) PersistSlot {
  uint8_t persistBuf[RADIOLIB_LORAWAN_PERSISTENCE_BUF_SIZE];
  uint8_t magic;
  uint16_t crc;
};

struct __attribute__((packed)) FramSlot {
  uint8_t sessBuf[RADIOLIB_LORAWAN_SESSION_BUF_SIZE];
  uint32_t seq;         // Monotónne rastúce poradové číslo zápisu (nikdy sa nenuluje pri joine!)
  uint8_t relayMask;    // Bitová maska 8 relé / LED
  uint8_t roundParity;  // Príznak kola kruhu (0=PARNE, 1=NEPARNE)
  uint8_t magic;        // Platný podpis 0xA5 (zapisuje sa až na konci)
  uint16_t crc;         // CRC16-Modbus nad celým slotom (posledné 2 B)
};

static_assert(sizeof(PersistSlot) <= FRAM_SLOT_SIZE, "PersistSlot prekrocil 512 bajtov!");
static_assert(sizeof(FramSlot) <= FRAM_SLOT_SIZE, "FramSlot prekrocil 512 bajtov!");
uint8_t framCorruptedSlots = 0;  // Počet poškodených slotov po prerušenom zápise

uint8_t persistBuf[RADIOLIB_LORAWAN_PERSISTENCE_BUF_SIZE];
uint8_t sessBuf[RADIOLIB_LORAWAN_SESSION_BUF_SIZE];

uint16_t currentSlotIndex = 0;
uint8_t currentParity = 0;
uint32_t currentSeq = 0;
bool framHasValidData = false;
uint32_t writesSinceBoot = 0;

// [AUDIT K3] Zápisy sa už NEblokujú trvalo po jednej I2C chybe. Blokujú sa len vtedy,
// ak sa pri štarte nepodarilo spoľahlivo prečítať FRAM (inak by zápis s nízkym seq
// alebo nulovým DevNonce prepísal novšie dáta).
bool framRingScanOk      = false;  // true = kruhový buffer bol pri štarte úspešne prečítaný
bool framPersistReadOk   = false;  // true = slot #63 sa podarilo prečítať (aj keď bol prázdny)
#define FRAM_IO_RETRIES 3

void i2cBusRecovery(uint8_t sdaPin, uint8_t sclPin) {
  pinMode(sdaPin, INPUT_PULLUP);
  pinMode(sclPin, OUTPUT);
  digitalWrite(sclPin, HIGH);
  delayMicroseconds(10);

  uint8_t clocks = 0;
  for (uint8_t i = 0; i < 9; i++) {
    if (digitalRead(sdaPin) == HIGH) break;
    clocks++;
    digitalWrite(sclPin, LOW);
    delayMicroseconds(10);
    digitalWrite(sclPin, HIGH);
    delayMicroseconds(10);
  }

  pinMode(sdaPin, OUTPUT);
  digitalWrite(sdaPin, LOW);
  delayMicroseconds(10);
  digitalWrite(sclPin, HIGH);
  delayMicroseconds(10);
  digitalWrite(sdaPin, HIGH);
  delayMicroseconds(10);
  pinMode(sdaPin, INPUT_PULLUP);

  if (clocks > 0) {
    DBG_PRINTF("[I2C RECOVERY] SDA uvolnena po %u taktoch SCL!\n", clocks);
  }
}

uint16_t calcBufferCRC(const uint8_t* ptr, size_t lenWithoutCrc) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < lenWithoutCrc; i++) {
    crc ^= ptr[i];
    for (uint8_t b = 0; b < 8; b++) {
      if (crc & 0x0001) crc = (crc >> 1) ^ 0xA001;
      else crc >>= 1;
    }
  }
  return crc;
}

static uint8_t framWriteBytesOnce(uint16_t memAddr, const uint8_t* data, size_t len) {
  digitalWrite(FRAM_WP_PIN, LOW);
  delayMicroseconds(5);

  uint8_t lastErr = 0;
  size_t offset = 0;
  while (offset < len) {
    size_t chunk = min((size_t)32, len - offset);
    uint16_t addr = memAddr + offset;
    Wire.beginTransmission(FRAM_I2C_ADDR);
    Wire.write((uint8_t)(addr >> 8));
    Wire.write((uint8_t)(addr & 0xFF));
    Wire.write(data + offset, chunk);
    lastErr = Wire.endTransmission();
    if (lastErr != 0) break;
    offset += chunk;
  }

  digitalWrite(FRAM_WP_PIN, HIGH);
  return lastErr;
}

// [AUDIT K3] Obnova I2C zbernice po NACK/timeoute (ESD, rušenie od cievok relé)
static void framI2cReinit() {
  Wire.end();
  i2cBusRecovery(FRAM_SDA_PIN, FRAM_SCL_PIN);
  Wire.setSDA(FRAM_SDA_PIN);
  Wire.setSCL(FRAM_SCL_PIN);
  Wire.begin();
  Wire.setClock(400000);
  Wire.setTimeout(50);
}

uint8_t framWriteBytes(uint16_t memAddr, const uint8_t* data, size_t len) {
  uint8_t err = 0;
  for (uint8_t attempt = 0; attempt < FRAM_IO_RETRIES; attempt++) {
    err = framWriteBytesOnce(memAddr, data, len);
    if (err == 0) return 0;
    DBG_PRINTF("[FRAM] Zapis zlyhal (err=%u), pokus %u/%u -> I2C recovery\n", err, attempt + 1, FRAM_IO_RETRIES);
    framI2cReinit();
    watchdog_update();
  }
  return err;
}

static bool framReadBytesOnce(uint16_t memAddr, uint8_t* buf, size_t len);
bool framReadBytes(uint16_t memAddr, uint8_t* buf, size_t len) {
  for (uint8_t attempt = 0; attempt < FRAM_IO_RETRIES; attempt++) {
    if (framReadBytesOnce(memAddr, buf, len)) return true;
    framI2cReinit();
    watchdog_update();
  }
  return false;
}

static bool framReadBytesOnce(uint16_t memAddr, uint8_t* buf, size_t len) {
  size_t offset = 0;
  while (offset < len) {
    size_t chunk = min((size_t)32, len - offset);
    uint16_t addr = memAddr + offset;
    Wire.beginTransmission(FRAM_I2C_ADDR);
    Wire.write((uint8_t)(addr >> 8));
    Wire.write((uint8_t)(addr & 0xFF));
    if (Wire.endTransmission(false) != 0) return false;
    uint8_t received = Wire.requestFrom((uint8_t)FRAM_I2C_ADDR, (uint8_t)chunk);
    if (received != chunk) return false;
    for (size_t i = 0; i < chunk; i++) {
      buf[offset + i] = Wire.read();
    }
    offset += chunk;
  }
  return true;
}
void framFormatZero() {
  DBG_PRINTLN("\n[FFRST] Formatujem celych 32 768 bajtov FRAM na 0x00...");
  uint8_t zeros[64];
  memset(zeros, 0x00, sizeof(zeros));
  for (uint32_t addr = 0; addr < FRAM_TOTAL_BYTES; addr += sizeof(zeros)) {
    framWriteBytes((uint16_t)addr, zeros, sizeof(zeros));
    watchdog_update();
  }
  memset(persistBuf, 0x00, sizeof(persistBuf));
  memset(sessBuf, 0x00, sizeof(sessBuf));
  currentSeq = 0;
  framHasValidData = false;
  DBG_PRINTLN("[FFRST] Hotovo! FRAM je vymazana (0x00).\n");
}
#define FRAM_CONFIG_ADDR   (FRAM_PERSIST_SLOT * FRAM_SLOT_SIZE + 256) // Adresa 32512 (256 B voľných v slote #63)

struct __attribute__((packed)) NodeConfigBlock {
  uint8_t  customKeysValid;   // 1 = vlastné kľúče z FRAM, 0 = odvodené AES-128 z ID64
  uint64_t customDevEUI;
  uint64_t customJoinEUI;
  uint8_t  customAppKey[16];
  uint32_t customDevAddr;
  uint8_t  customNwkSKey[16];
  uint8_t  customAppSKey[16];
  uint8_t  gpsValid;          // 1 = uložené platné statické GPS súradnice
  float    gpsLat;
  float    gpsLon;
  int16_t  gpsAlt;
  uint8_t  magic;             // 0xA5
  uint16_t crc;               // CRC16-Modbus
};
static_assert(sizeof(NodeConfigBlock) <= 256, "NodeConfigBlock prekrocil 256 bajtov!");

NodeConfigBlock nodeCfg;

bool framLoadNodeConfig() {
  NodeConfigBlock tmp;
  if (!framReadBytes(FRAM_CONFIG_ADDR, (uint8_t*)&tmp, sizeof(NodeConfigBlock))) {
    memset(&nodeCfg, 0x00, sizeof(NodeConfigBlock));
    return false;
  }
  if (tmp.magic == FRAM_MAGIC && tmp.crc == calcBufferCRC((const uint8_t*)&tmp, sizeof(NodeConfigBlock) - 2)) {
    memcpy(&nodeCfg, &tmp, sizeof(NodeConfigBlock));
    DBG_PRINTF("[FRAM CFG] Nacitana konfiguracia (CustomKeys=%u, GPS=%u)\n", nodeCfg.customKeysValid, nodeCfg.gpsValid);
    return true;
  }
  memset(&nodeCfg, 0x00, sizeof(NodeConfigBlock));
  return false;
}

bool framSaveNodeConfig() {
  nodeCfg.magic = FRAM_MAGIC;
  nodeCfg.crc = calcBufferCRC((const uint8_t*)&nodeCfg, sizeof(NodeConfigBlock) - 2);
  return (framWriteBytes(FRAM_CONFIG_ADDR, (const uint8_t*)&nodeCfg, sizeof(NodeConfigBlock)) == 0);
}

void framFormatSessionOnly() {
  uint8_t zeros[64];
  memset(zeros, 0x00, sizeof(zeros));
#ifdef FFRST_WIPE_DEVNONCE
  // Pôvodné správanie: zmaže aj slot #63 (DevNonce) -> LNS (LoRaWAN 1.0.4+) môže odmietnuť join
  DBG_PRINTLN("\n[FFRST] Formatujem relaciu a Persistence (vlastne kluce a GPS ostanu zachovane)...");
  const uint32_t endAddr = FRAM_CONFIG_ADDR;
  memset(persistBuf, 0x00, sizeof(persistBuf));
#else
  // [AUDIT S4] Slot #63 (DevNonce/Persistence) zostáva zachovaný
  DBG_PRINTLN("\n[FFRST] Formatujem relaciu (DevNonce, vlastne kluce a GPS ostanu zachovane)...");
  const uint32_t endAddr = (uint32_t)FRAM_PERSIST_SLOT * FRAM_SLOT_SIZE;
#endif
  for (uint32_t addr = 0; addr < endAddr; addr += sizeof(zeros)) {
    framWriteBytes((uint16_t)addr, zeros, sizeof(zeros));
    watchdog_update();
  }
  memset(sessBuf, 0x00, sizeof(sessBuf));
  currentSeq = 0;
  framHasValidData = false;
  DBG_PRINTLN("[FFRST] Hotovo! Relacia vymazana.\n");
}
// Uloženie Persistence bufferu (DevNonce, join parametre) do vyhradeného slotu #63
void framWritePersist() {
  // [AUDIT K3] Blokujeme len ak sa slot #63 pri štarte nepodarilo prečítať
  // (inak by sa nulový DevNonce zapísal cez platný)
  if (!framPersistReadOk) return;
  PersistSlot ps;
  memcpy(ps.persistBuf, persistBuf, sizeof(persistBuf));
  ps.magic = FRAM_MAGIC;
  ps.crc = calcBufferCRC((const uint8_t*)&ps, sizeof(PersistSlot) - 2);

  uint8_t err = framWriteBytes(FRAM_PERSIST_SLOT * FRAM_SLOT_SIZE, (const uint8_t*)&ps, sizeof(PersistSlot));
  if (err != 0) {
    framHealthy = false;
    lastErrorCode = 0x10;
    DBG_PRINTF("[FRAM CHYBA] Zapis Persistence zlyhal (err=%u)\n", err);
  } else {
    framHealthy = true;
    DBG_PRINTLN("[FRAM] Persistence buffer (DevNonce) ulozeny do slotu #63");
  }
}

bool framReadPersist() {
  PersistSlot ps;
  if (!framReadBytes(FRAM_PERSIST_SLOT * FRAM_SLOT_SIZE, (uint8_t*)&ps, sizeof(PersistSlot))) {
    framHealthy = false;
    framPersistReadOk = false;
    lastErrorCode = 0x10;
    return false;
  }
  framPersistReadOk = true;
  if (ps.magic == FRAM_MAGIC && ps.crc == calcBufferCRC((const uint8_t*)&ps, sizeof(PersistSlot) - 2)) {
    memcpy(persistBuf, ps.persistBuf, sizeof(persistBuf));
    DBG_PRINTLN("[FRAM] Platny Persistence buffer nacitany zo slotu #63");
    return true;
  }
  memset(persistBuf, 0x00, sizeof(persistBuf));
  return false;
}

// Oficiálne RadioLib callbacky pre automatickú správu relácie a perzistencie
void storeP(uint8_t* b, size_t n) {
  memcpy(persistBuf, b, n);
  framWritePersist();
}
void restoreP(uint8_t* b, size_t n) {
  memcpy(b, persistBuf, n);
}
void storeS(uint8_t* b, size_t n) {
  memcpy(sessBuf, b, n);
}
void restoreS(uint8_t* b, size_t n) {
  memcpy(b, sessBuf, n);
}

bool framLoadLatest(uint8_t& outRelays) {
  uint32_t bestSeq = 0;
  uint8_t bestRelays = 0, bestParity = 0;
  uint16_t bestSlot = 0;
  bool found = false;

  FramSlot s;
  for (uint16_t slotIdx = 0; slotIdx < FRAM_RING_SLOTS; slotIdx++) {
    if (!framReadBytes(slotIdx * FRAM_SLOT_SIZE, (uint8_t*)&s, sizeof(FramSlot))) {
      framHealthy = false;
      framRingScanOk = false;
      lastErrorCode = 0x10;
      // [AUDIT S1] Neúplné prehľadávanie -> sessBuf môže obsahovať starú reláciu. Zahodiť!
      memset(sessBuf, 0x00, sizeof(sessBuf));
      outRelays = 0x00;
      return false;
    }
    if (s.magic == FRAM_MAGIC && s.crc == calcBufferCRC((const uint8_t*)&s, sizeof(FramSlot) - 2)) {
      if (!found || s.seq > bestSeq) {
        found = true;
        bestSeq = s.seq;
        bestRelays = s.relayMask;
        bestParity = s.roundParity;
        bestSlot = slotIdx;
        memcpy(sessBuf, s.sessBuf, sizeof(sessBuf));
      }
    }
  }

  framHealthy = true;
  framRingScanOk = true;
  if (!found) {
    DBG_PRINTLN("[FRAM] Prazdna pamät -> cisty start od seq=0, Kolo=0 (PARNE)");
    memset(sessBuf, 0x00, sizeof(sessBuf));
    outRelays = 0x00;
    return false;
  }

  DBG_PRINTF("[FRAM] Posledny platny slot #%u | seq=%lu, Rele=0x%02X, Kolo=%u (%s)\n",
             bestSlot, (unsigned long)bestSeq, bestRelays,
             bestParity, bestParity == 0 ? "PARNE" : "NEPARNE");

  uint8_t corruptedAfter = 0;
  for (uint8_t offset = 1; offset <= 3; offset++) {
    uint16_t checkSlot = (bestSlot + offset) % FRAM_RING_SLOTS;
    FramSlot sNext;
    // [AUDIT N3] Pri chybe čítania nevyhodnocovať neinicializovaný buffer
    if (!framReadBytes(checkSlot * FRAM_SLOT_SIZE, (uint8_t*)&sNext, sizeof(FramSlot))) break;

    bool isZero = (sNext.magic == 0x00 && sNext.crc == 0x0000);
    bool isValidOtherRound = (sNext.magic == FRAM_MAGIC && sNext.crc == calcBufferCRC((const uint8_t*)&sNext, sizeof(FramSlot) - 2) && sNext.roundParity != bestParity);

    if (isZero || isValidOtherRound) {
      break;
    } else if (sNext.magic != FRAM_MAGIC || sNext.crc != calcBufferCRC((const uint8_t*)&sNext, sizeof(FramSlot) - 2)) {
      corruptedAfter++;
      DBG_PRINTF("  -> Slot #%u: CORRUPTED (preruseny zapis!)\n", checkSlot);
    } else {
      break;
    }
  }

  currentSlotIndex = (bestSlot + corruptedAfter) % FRAM_RING_SLOTS;
  currentParity = bestParity;
  // [AUDIT N2] Ak poškodené sloty presiahli slot #62, kolo (parita) sa už prepnulo
  if ((uint16_t)(bestSlot + corruptedAfter) >= FRAM_RING_SLOTS) currentParity = !bestParity;
  currentSeq = bestSeq + corruptedAfter;
  framCorruptedSlots = corruptedAfter;
  framHasValidData = true;
  outRelays = bestRelays;
  return true;
}

void framSaveNext(uint8_t relayMask) {
  // [AUDIT K3] Blokujeme iba ak kruhový buffer nebol pri štarte prečítaný (riziko prepísania
  // novších dát nižším seq). Prechodná I2C chyba už neblokuje.
  if (!framRingScanOk) return;

  uint16_t nextSlot = 0;
  uint8_t nextParity = 0;

  if (framHasValidData) {
    nextSlot = (currentSlotIndex + 1) % FRAM_RING_SLOTS;
    nextParity = (nextSlot <= currentSlotIndex) ? !currentParity : currentParity;
  }

  currentSeq++;
  FramSlot s;
  memcpy(s.sessBuf, sessBuf, sizeof(sessBuf));
  s.seq = currentSeq;
  s.relayMask = relayMask;
  s.roundParity = nextParity;
  s.magic = FRAM_MAGIC;
  s.crc = calcBufferCRC((const uint8_t*)&s, sizeof(FramSlot) - 2);

#ifdef FRAM_STRESS_TEST_DEBUG
  writesSinceBoot++;
  if (writesSinceBoot >= 3) {
    uint32_t crashMs = random(1, 9);
    DBG_PRINTF("[STRESS TEST] WDT reset za %lu ms pocas zapisu slotu #%u!\n", (unsigned long)crashMs, nextSlot);
    if (Serial) Serial.flush();
    watchdog_enable(crashMs, 1);
  }
#endif

  uint8_t err = framWriteBytes(nextSlot * FRAM_SLOT_SIZE, (const uint8_t*)&s, sizeof(FramSlot));

#ifdef FRAM_STRESS_TEST_DEBUG
  if (writesSinceBoot >= 3) {
    while (true) { tight_loop_contents(); }
  }
#endif

  if (err != 0) {
    framHealthy = false;
    lastErrorCode = 0x10;
    DBG_PRINTF("[FRAM CHYBA] I2C zapis zlyhal (err=%u)!\n", err);
    return;
  }

  FramSlot verifySlot;
  if (!framReadBytes(nextSlot * FRAM_SLOT_SIZE, (uint8_t*)&verifySlot, sizeof(FramSlot)) || verifySlot.magic != FRAM_MAGIC || verifySlot.crc != s.crc) {
    framHealthy = false;
    lastErrorCode = 0x11;
    DBG_PRINTLN("[FRAM CHYBA] Spatna verifikacia zapisu zlyhala!");
    return;
  }

  currentSlotIndex = nextSlot;
  currentParity = nextParity;
  framHasValidData = true;
  framHealthy = true;  // [AUDIT K3] Zotavenie po prechodnej chybe
  DBG_PRINTF("[FRAM] Ulozene do slotu #%u (seq=%lu, Kolo=%u [%s], FCntUp=%lu, Rele=0x%02X)\n",
             nextSlot, (unsigned long)currentSeq, nextParity,
             nextParity == 0 ? "PARNE" : "NEPARNE",
             (unsigned long)node.getFCntUp(), relayMask);
}
