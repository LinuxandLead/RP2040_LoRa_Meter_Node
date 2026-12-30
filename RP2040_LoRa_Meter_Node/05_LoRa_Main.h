// ============================================================================
// ZÁLOŽKA 05: LORAWAN KOMUNIKÁCIA (FPort 1, 3, 4, 10, 11), SETUP() A LOOP()
// ============================================================================
bool pendingStatusAck = false;
uint32_t statusAckDueMs = 0;
bool pendingGpsSend = false;
uint32_t gpsSendDueMs = 0;

// [AUDIT K1] Overené v RadioLib 8.0.0 (LoRaWAN.cpp, parseDownlink): *lenDown sa na vstupe NEčíta
// ako kapacita, knižnica urobí memcpy(data, payload, payLen) s payLen až 242 B
// (RADIOLIB_LORAWAN_MAX_PAYLOAD_SIZE). Buffer preto musí mať aspoň túto veľkosť.
#define DL_BUF_SIZE 256
static_assert(DL_BUF_SIZE > RADIOLIB_LORAWAN_MAX_PAYLOAD_SIZE, "DL_BUF_SIZE je mensi ako max. LoRaWAN payload");
static uint8_t txDlBuf[DL_BUF_SIZE];     // downlink v RX1/RX2 po uplinku
static uint8_t classCDlBuf[DL_BUF_SIZE]; // asynchrónny Class C downlink

// [AUDIT K2] Rezerva FCntUp pri každej obnovenej relácii (pokryje reset počas RX1/RX2,
// t.j. medzi odvysielaním rámca a volaním saveSessionBuffer() v RadioLib)
#ifndef FCNT_BOOT_RESERVE
#define FCNT_BOOT_RESERVE 3UL
#endif

// Prahy napájania (všetky sa dajú prepísať v .ino PRED #include záložiek)
#ifndef RELAY_VSYS_ON_MIN
#define RELAY_VSYS_ON_MIN     4.58f   // zopnutie relé (priemer 16 vzoriek)
#endif
#ifndef UV_CRITICAL_V
#define UV_CRITICAL_V         4.10f   // kritický pokles -> vypnutie cievok
#endif
#ifndef UV_RECOVER_V
#define UV_RECOVER_V          4.50f   // zotavenie po kritickom poklese
#endif
#define UV_WAIT_TIMEOUT_MS    60000UL // [AUDIT V2] max. blokovanie čakania na zotavenie
// [AUDIT P1] Prahy zdravia napájania (rozhodujú FPort 1 vs. FPort 10)
#ifndef VSYS_WARN_LOW_V
#define VSYS_WARN_LOW_V       4.50f   // pod týmto prahom -> powerHealthy = false
#endif
#ifndef VSYS_OK_LOW_V
#define VSYS_OK_LOW_V         4.58f   // od tohto prahu -> powerHealthy = true (hysterézia)
#endif
#ifndef VSYS_BOOT_MIN_V
#define VSYS_BOOT_MIN_V       4.45f   // prah zopnutia relé pri štarte
#endif

uint8_t errQ[4][2];
uint8_t errN = 0;

void queueError(uint8_t c, uint8_t s) {
  if (errN < 4) {
    errQ[errN][0] = c;
    errQ[errN][1] = s;
    errN++;
  }
}

void blinkLed1NonDestructive(uint8_t count) {
  for (uint8_t i = 0; i < count; i++) {
    digitalWrite(BOARD_LED_PIN, HIGH);
    delay(160);
    watchdog_update();
    digitalWrite(BOARD_LED_PIN, LOW);
    if (i + 1 < count) {
      delay(160);
      watchdog_update();
    }
  }
}

void processDownlink(const uint8_t* data, size_t len, uint8_t fport);

void scheduleStatusAck(uint32_t delayMs = 2000UL) {
  pendingStatusAck = true;
  statusAckDueMs = millis() + delayMs;
}

void scheduleGpsSend(uint32_t delayMs = 4000UL) {
  if (nodeCfg.gpsValid == 1) {
    pendingGpsSend = true;
    gpsSendDueMs = millis() + delayMs;
  }
}

void enterDebugMode(const char* source) {
  debugModeActive = true;
  if (Serial) {
    Serial.printf("\n=== DEBUG REZIM AKTIVNY (%s) ===\n", source);
    Serial.println("Dostupne prikazy: DIAG | KEYS | GPS <lat> <lon> <alt> | ADDKEYS <deveui> <joineui> <appkey> <devaddr> <nwkskey> <appskey> | CLEARCFG\n");
  }
  blinkLed1NonDestructive(2);
  scheduleStatusAck(1000UL);
}

void exitDebugMode(const char* source) {
  if (Serial) {
    Serial.printf("\n[%s] OSTRA PREVADZKA\n", source);
    Serial.flush();
  }
  debugModeActive = false;
  blinkLed1NonDestructive(3);
  scheduleStatusAck(1000UL);
}

bool parseHexBytes(const String& hexStr, uint8_t* outBuf, size_t expectedBytes) {
  if (hexStr.length() != expectedBytes * 2) return false;
  for (size_t i = 0; i < expectedBytes; i++) {
    char hi = hexStr[i * 2];
    char lo = hexStr[i * 2 + 1];
    uint8_t vHi = (hi >= '0' && hi <= '9') ? (hi - '0') : ((hi >= 'A' && hi <= 'F') ? (hi - 'A' + 10) : ((hi >= 'a' && hi <= 'f') ? (hi - 'a' + 10) : 0xFF));
    uint8_t vLo = (lo >= '0' && lo <= '9') ? (lo - '0') : ((lo >= 'A' && lo <= 'F') ? (lo - 'A' + 10) : ((lo >= 'a' && lo <= 'f') ? (lo - 'a' + 10) : 0xFF));
    if (vHi == 0xFF || vLo == 0xFF) return false;
    outBuf[i] = (vHi << 4) | vLo;
  }
  return true;
}

void printSerialDiagnostics() {
  if (!Serial) return;
  float vNow = measureVsysFiltered(16, true);
  Serial.println("\n================ NODE DIAGNOSTICS (USB) ================");
  Serial.printf("DevEUI   : %016llX (Keys: %s)\n", (unsigned long long)derivedDevEUI,
                nodeCfg.customKeysValid ? "FRAM_CUSTOM" : "AES128_ID64");
  Serial.printf("Edition  : %s (GP26=%d)\n", isIndustryEdition ? "INDUSTRY" : "STANDARD", digitalRead(HW_REV_PIN));
  Serial.printf("Mode     : %s | Coax: +%u dB (MaxTX: %u dBm) | Debug: %s\n",
                isOtaaMode ? "OTAA" : "ABP", coaxLossDb, customEU868.powerMax,
                debugModeActive ? "ON" : "OFF");
  Serial.printf("Power    : VSYS = %.2f V | Healthy = %s | RelaysPending = %s\n",
                vNow, powerHealthy ? "OK" : "WARN", relaysPending ? "YES" : "NO");
  Serial.printf("FRAM     : %s | Slot = #%u | Round = %s | Seq = %lu\n",
                framHealthy ? "OK" : "ERROR", currentSlotIndex,
                currentParity ? "NEPARNE" : "PARNE", (unsigned long)currentSeq);
  if (nodeCfg.gpsValid == 1) {
    Serial.printf("GPS FRAM : Lat = %.6f | Lon = %.6f | Alt = %d m\n",
                  nodeCfg.gpsLat, nodeCfg.gpsLon, nodeCfg.gpsAlt);
  } else {
    Serial.println("GPS FRAM : Nenastavene (pouzite: GPS <lat> <lon> <alt>)");
  }
  Serial.printf("LoRaWAN  : FCntUp = %lu | ErrQueue = %u | LastErr = 0x%02X\n",
                (unsigned long)node.getFCntUp(), errN, lastErrorCode);
  Serial.printf("Relays   : Mask = 0x%02X (0b%c%c%c%c%c%c%c%c)\n",
                currentRelayMask,
                (currentRelayMask & 0x80) ? '1' : '0', (currentRelayMask & 0x40) ? '1' : '0',
                (currentRelayMask & 0x20) ? '1' : '0', (currentRelayMask & 0x10) ? '1' : '0',
                (currentRelayMask & 0x08) ? '1' : '0', (currentRelayMask & 0x04) ? '1' : '0',
                (currentRelayMask & 0x02) ? '1' : '0', (currentRelayMask & 0x01) ? '1' : '0');
  Serial.printf("RS485    : LastRead = %s | Power = %.1f W | cos(phi) = %.2f (%s)\n",
                lastMeterReadOk ? "OK" : "FAIL", lastPowerW, lastCosPhi,
                cosPhiHealthy ? "OK" : "LOW");
  Serial.println("========================================================\n");
}

void checkSerialKeysCommand() {
  static String rxBuf = "";
  while (Serial && Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c != '\n') {
      if (rxBuf.length() < 240) rxBuf += c;
      continue;
    }

    String line = rxBuf;
    rxBuf = "";
    line.trim();
    if (line.length() == 0) continue;

    if (!debugModeActive) {
      Serial.println("[LOCKED] Uzol je v ostrej prevadzke. Podrzte tlacidlo FFRST (GP28) na 10 s pre vstup do DEBUG rezimu.");
      continue;
    }

    if (line.equalsIgnoreCase("KEYS")) {
      printProvisioningQR(isOtaaMode);
      continue;
    }
    if (line.equalsIgnoreCase("DIAG")) {
      printSerialDiagnostics();
      continue;
    }
    if (line.equalsIgnoreCase("CLEARCFG")) {
      memset(&nodeCfg, 0x00, sizeof(NodeConfigBlock));
      if (framSaveNodeConfig()) {
        Serial.println("[FRAM CFG] Vlastne kluce a GPS vymazane. Po restarte sa pouziju predvolene AES-128 kluce.");
      } else {
        Serial.println("[FRAM CFG CHYBA] Zapis do FRAM zlyhal!");
      }
      continue;
    }

    if (line.startsWith("GPS ") || line.startsWith("gps ")) {
      String args = line.substring(4);
      args.replace(',', ' ');
      args.trim();
      int sp1 = args.indexOf(' ');
      int sp2 = (sp1 > 0) ? args.indexOf(' ', sp1 + 1) : -1;
      if (sp1 <= 0 || sp2 <= sp1) {
        Serial.println("[GPS CHYBA] Format: GPS <lat> <lon> <alt>  (napr. GPS 48.865251 17.836614 440)");
        continue;
      }
      float lat = args.substring(0, sp1).toFloat();
      float lon = args.substring(sp1 + 1, sp2).toFloat();
      int alt = args.substring(sp2 + 1).toInt();
      if (lat < -90.0f || lat > 90.0f || lon < -180.0f || lon > 180.0f || (lat == 0.0f && lon == 0.0f)) {
        Serial.println("[GPS CHYBA] Neplatne suradnice (rozsah Lat -90..90, Lon -180..180).");
        continue;
      }
      nodeCfg.gpsValid = 1;
      nodeCfg.gpsLat = lat;
      nodeCfg.gpsLon = lon;
      nodeCfg.gpsAlt = (int16_t)constrain(alt, -1000, 30000);
      if (framSaveNodeConfig()) {
        Serial.printf("[GPS OK] Ulozene do FRAM: Lat=%.6f, Lon=%.6f, Alt=%d m (zaradene na odoslanie FPort 11)\n",
                      nodeCfg.gpsLat, nodeCfg.gpsLon, nodeCfg.gpsAlt);
        scheduleGpsSend(1500UL);
      } else {
        Serial.println("[GPS CHYBA] Zapis do FRAM zlyhal!");
      }
      continue;
    }

    if (line.startsWith("ADDKEYS ") || line.startsWith("addkeys ")) {
      String tok[6];
      int pos = 8;
      bool badFmt = false;
      for (int i = 0; i < 6; i++) {
        while (pos < (int)line.length() && line[pos] == ' ') pos++;
        int nextSp = line.indexOf(' ', pos);
        if (nextSp < 0 && i < 5) {
          badFmt = true;
          break;
        }
        tok[i] = (nextSp < 0) ? line.substring(pos) : line.substring(pos, nextSp);
        pos = nextSp + 1;
      }
      if (badFmt) {
        Serial.println("[ADDKEYS CHYBA] Format: ADDKEYS <DEVEUI_16H> <JOINEUI_16H> <APPKEY_32H> <DEVADDR_8H> <NWKSKEY_32H> <APPSKEY_32H>");
        continue;
      }
      uint8_t bDevEui[8], bJoinEui[8], bAppKey[16], bDevAddr[4], bNwk[16], bAppS[16];
      if (!parseHexBytes(tok[0], bDevEui, 8) || !parseHexBytes(tok[1], bJoinEui, 8) || !parseHexBytes(tok[2], bAppKey, 16) || !parseHexBytes(tok[3], bDevAddr, 4) || !parseHexBytes(tok[4], bNwk, 16) || !parseHexBytes(tok[5], bAppS, 16)) {
        Serial.println("[ADDKEYS CHYBA] Neplatna dlzka alebo HEX znaky v klucoch!");
        continue;
      }
      uint64_t newDevEui = 0, newJoinEui = 0;
      for (int i = 0; i < 8; i++) {
        newDevEui = (newDevEui << 8) | bDevEui[i];
        newJoinEui = (newJoinEui << 8) | bJoinEui[i];
      }
      uint32_t newDevAddr = ((uint32_t)bDevAddr[0] << 24) | ((uint32_t)bDevAddr[1] << 16) | ((uint32_t)bDevAddr[2] << 8) | (uint32_t)bDevAddr[3];

      nodeCfg.customKeysValid = 1;
      nodeCfg.customDevEUI = newDevEui;
      nodeCfg.customJoinEUI = newJoinEui;
      nodeCfg.customDevAddr = newDevAddr;
      memcpy(nodeCfg.customAppKey, bAppKey, 16);
      memcpy(nodeCfg.customNwkSKey, bNwk, 16);
      memcpy(nodeCfg.customAppSKey, bAppS, 16);

      if (framSaveNodeConfig()) {
        Serial.printf("[ADDKEYS OK] Vlastne kluce ulozene do FRAM (DevEUI=%016llX, DevAddr=%08lX). Pre aktivaciu restartujte uzol!\n",
                      (unsigned long long)newDevEui, (unsigned long)newDevAddr);
      } else {
        Serial.println("[ADDKEYS CHYBA] Zapis do FRAM zlyhal!");
      }
      continue;
    }
    Serial.println("[NEZNAMY PRIKAZ] Povolene: DIAG | KEYS | GPS    | ADDKEYS ... | CLEARCFG");
  }
}
void encodeFloat32BE(float val, uint8_t* outBuf) {
  uint32_t raw;
  memcpy(&raw, &val, sizeof(uint32_t));
  outBuf[0] = (uint8_t)((raw >> 24) & 0xFF);
  outBuf[1] = (uint8_t)((raw >> 16) & 0xFF);
  outBuf[2] = (uint8_t)((raw >> 8) & 0xFF);
  outBuf[3] = (uint8_t)(raw & 0xFF);
}

bool sendGpsLocationFPort11() {
  if (nodeCfg.gpsValid != 1) return true;

  // 9 B kompaktný GPS formát (signed 24-bit BE: Lat 0.0001°, Lon 0.0001°, Alt 0.01 m — dekóduje vlastný JS codec)
  int32_t lat24 = (int32_t)roundf(nodeCfg.gpsLat * 10000.0f);
  int32_t lon24 = (int32_t)roundf(nodeCfg.gpsLon * 10000.0f);
  int32_t alt24 = (int32_t)nodeCfg.gpsAlt * 100L;

  uint8_t payload[9];
  payload[0] = (uint8_t)((lat24 >> 16) & 0xFF);
  payload[1] = (uint8_t)((lat24 >> 8) & 0xFF);
  payload[2] = (uint8_t)(lat24 & 0xFF);
  payload[3] = (uint8_t)((lon24 >> 16) & 0xFF);
  payload[4] = (uint8_t)((lon24 >> 8) & 0xFF);
  payload[5] = (uint8_t)(lon24 & 0xFF);
  payload[6] = (uint8_t)((alt24 >> 16) & 0xFF);
  payload[7] = (uint8_t)((alt24 >> 8) & 0xFF);
  payload[8] = (uint8_t)(alt24 & 0xFF);

  uint8_t* dlBuf = txDlBuf;
  size_t dlLen = DL_BUF_SIZE;
  LoRaWANEvent_t upEvt, dlEvt;

  watchdog_update();
  isRadioTxActive = true;
  int16_t state = node.sendReceive(payload, sizeof(payload), FPORT_GPS_LOCATION, dlBuf, &dlLen, false, &upEvt, &dlEvt);
  isRadioTxActive = false;
  watchdog_update();

  framSaveNext(currentRelayMask);  // [AUDIT K2] uložiť aj pri chybe (RadioLib po chybe TX zvýši FCntUp a volá storeS)
  if (state >= RADIOLIB_ERR_NONE) {
    DBG_PRINTF("[TX GPS FPort 11 OK] FCntUp=%lu (Lat=%.6f, Lon=%.6f, Alt=%dm)\n",
               (unsigned long)node.getFCntUp(), nodeCfg.gpsLat, nodeCfg.gpsLon, nodeCfg.gpsAlt);
    if (state > 0 && dlLen > 0) {
      processDownlink(dlBuf, dlLen, dlEvt.fPort);
    }
    return true;
  }

  DBG_PRINTF("[TX GPS FPort 11 ODLOZENY] RadioLib kod=%d\n", state);
  return false;
}

bool sendStatusReportFPort4() {
  uint8_t payload[9];
  float vNow = measureVsysFiltered(16, true);
  payload[0] = (uint8_t)constrain((int)roundf(vNow * 10.0f), 0, 255);

  uint8_t flags = 0;
  if (framHealthy) flags |= (1 << 0);
  if (lastMeterReadOk) flags |= (1 << 1);
  if (powerHealthy) flags |= (1 << 2);
  if (isIndustryEdition) flags |= (1 << 3);
  if (isOtaaMode) flags |= (1 << 4);
  if (cosPhiHealthy) flags |= (1 << 5);
  if (debugModeActive) flags |= (1 << 6);  // Bit 6: Indikácia aktívneho DEBUG režimu pre LNS
  if (relaysPending) flags |= (1 << 7);    // [AUDIT N1] Bit 7: maska je požadovaná, relé zatiaľ NEZOPNUTÉ
  payload[1] = flags;

  payload[2] = currentRelayMask;
  payload[3] = (uint8_t)((currentSlotIndex & 0x3F) | (currentParity ? 0x80 : 0x00));
  payload[4] = coaxLossDb;
  payload[5] = lastErrorCode;

  uint8_t cosPct = (uint8_t)constrain((int)roundf(fabsf(lastCosPhi) * 100.0f), 0, 100);
  uint16_t pwrU16 = (uint16_t)constrain((int)roundf(fabsf(lastPowerW)), 0, 65535);
  payload[6] = cosPct;
  payload[7] = (uint8_t)((pwrU16 >> 8) & 0xFF);
  payload[8] = (uint8_t)(pwrU16 & 0xFF);

  uint8_t* dlBuf = txDlBuf;
  size_t dlLen = DL_BUF_SIZE;
  LoRaWANEvent_t upEvt, dlEvt;

  watchdog_update();
  isRadioTxActive = true;
  int16_t state = node.sendReceive(payload, sizeof(payload), FPORT_ONDEMAND_STATUS, dlBuf, &dlLen, false, &upEvt, &dlEvt);
  isRadioTxActive = false;
  watchdog_update();

  framSaveNext(currentRelayMask);  // [AUDIT K2]
  if (state >= RADIOLIB_ERR_NONE) {
    DBG_PRINTF("[TX STATUS FPort 4 OK] FCntUp=%lu (Debug=%u)\n",
               (unsigned long)node.getFCntUp(), debugModeActive ? 1 : 0);
    if (state > 0 && dlLen > 0) {
      processDownlink(dlBuf, dlLen, dlEvt.fPort);
    }
    return true;
  }

  DBG_PRINTF("[TX STATUS FPort 4 ODLOZENY] RadioLib kod=%d (DutyCycle/TX)\n", state);
  return false;
}

// [AUDIT V1 + S5] Príkaz na relé: najprv perzistencia do FRAM, potom zopnutie
// a iba pri dostatočnom napätí (inak relaysPending -> zopne slučka po zotavení).
void applyRelayCommand(uint8_t newMask) {
  currentRelayMask = newMask;
  framSaveNext(newMask);
  float v = measureVsysFiltered(16, false);
  if (v >= RELAY_VSYS_ON_MIN) {
    setRelaysMask(newMask);
    relaysPending = false;
  } else {
    relaysPending = true;
    DBG_PRINTF("[POWER WARN] Prikaz na rele odlozeny, VSYS=%.2f V < %.2f V\n", v, RELAY_VSYS_ON_MIN);
  }
  scheduleStatusAck(2500UL);
}

void processDownlink(const uint8_t* data, size_t len, uint8_t fport) {
  if (len == 0 || fport != FPORT_DOWNLINK_CMD) return;

  DBG_PRINTF("[DOWNLINK FPort=%u] Prijate %u B: ", fport, (unsigned)len);
  for (size_t i = 0; i < len; i++) DBG_PRINTF("%02X ", data[i]);
  DBG_PRINTLN();

  if (len >= 2 && data[0] == 0xD0 && data[1] == 0x01) {
    scheduleStatusAck(500UL);
    return;
  }

  if (len >= 2 && data[0] == 0xD0 && data[1] == 0x02) {
    scheduleGpsSend(500UL);
    return;
  }

  if (len >= 2 && data[0] == 0xD0 && data[1] == 0x11) {
    enterDebugMode("DOWNLINK");
    return;
  }

  if (len >= 2 && data[0] == 0xD0 && data[1] == 0x10) {
    exitDebugMode("DOWNLINK");
    return;
  }

  // D0 20 + [Lat: int32 BE * 1e6] + [Lon: int32 BE * 1e6] + [Alt: int16 BE] (spolu 12 B)
  if (len >= 12 && data[0] == 0xD0 && data[1] == 0x20) {
    int32_t latMicro = ((int32_t)data[2] << 24) | ((int32_t)data[3] << 16) | ((int32_t)data[4] << 8) | (int32_t)data[5];
    int32_t lonMicro = ((int32_t)data[6] << 24) | ((int32_t)data[7] << 16) | ((int32_t)data[8] << 8) | (int32_t)data[9];
    int16_t altM = (int16_t)(((uint16_t)data[10] << 8) | (uint16_t)data[11]);

    float lat = (float)latMicro / 1000000.0f;
    float lon = (float)lonMicro / 1000000.0f;

    if (lat >= -90.0f && lat <= 90.0f && lon >= -180.0f && lon <= 180.0f && !(lat == 0.0f && lon == 0.0f)) {
      nodeCfg.gpsValid = 1;
      nodeCfg.gpsLat = lat;
      nodeCfg.gpsLon = lon;
      nodeCfg.gpsAlt = constrain(altM, (int16_t)-1000, (int16_t)30000);
      if (framSaveNodeConfig()) {
        DBG_PRINTF("[DOWNLINK GPS OK] Ulozene do FRAM: Lat=%.6f, Lon=%.6f, Alt=%d m\n",
                   nodeCfg.gpsLat, nodeCfg.gpsLon, nodeCfg.gpsAlt);
        scheduleGpsSend(1500UL);
      }
    }
    return;
  }

  if (len >= 2 && data[0] == 0xAF) {
    applyRelayCommand(data[1]);
    return;
  }

  if (len >= 2 && data[0] >= 0xA1 && data[0] <= 0xA8) {
    uint8_t relayIdx = (data[0] - 0xA1) + 1;
    uint8_t bit = (uint8_t)(1U << (relayIdx - 1));
    if (data[1] == 0x01 || data[1] == data[0]) {
      applyRelayCommand(currentRelayMask | bit);
    } else if (data[1] == 0x00) {
      applyRelayCommand(currentRelayMask & (uint8_t)~bit);
    }
  }
}

void sendUplinkWithDownlinkCheck(const uint8_t* payload, size_t len, uint8_t fport) {
  uint8_t* dlBuf = txDlBuf;
  size_t dlLen = DL_BUF_SIZE;
  LoRaWANEvent_t upEvt, dlEvent;

  watchdog_update();
  isRadioTxActive = true;
  int16_t state = node.sendReceive(payload, len, fport, dlBuf, &dlLen, false, &upEvt, &dlEvent);
  isRadioTxActive = false;
  watchdog_update();

  framSaveNext(currentRelayMask);  // [AUDIT K2]
  if (state >= RADIOLIB_ERR_NONE) {
    DBG_PRINTF("[TX OK] FPort=%u, FCntUp=%lu\n", fport, (unsigned long)node.getFCntUp());
    if (state > 0 && dlLen > 0) {
      processDownlink(dlBuf, dlLen, dlEvent.fPort);
    }
  } else {
    DBG_PRINTF("[TX CHYBA] RadioLib kod=%d\n", state);
  }
}

void sendErrorReportFPort3(uint8_t errCode, uint8_t subCode) {
  lastErrorCode = errCode;
  uint8_t payload[2] = { errCode, subCode };
  sendUplinkWithDownlinkCheck(payload, sizeof(payload), FPORT_ERROR_REPORT);
}

const uint32_t DAILY_DIAG_CYCLES = max(1UL, 86400000UL / UPLINK_INTERVAL_MS);
uint32_t dailyDiagCounter = DAILY_DIAG_CYCLES;
uint32_t lastUplinkMs = 0;
bool firstBootReading = !watchdog_enable_caused_reboot();
uint8_t undervoltageHits = 0;

uint32_t btnHoldStartMs = 0;
bool btnHoldHandled = false;

void checkDebugButton() {
  if (digitalRead(BTN_FFRST_PIN) == LOW) {
    if (btnHoldStartMs == 0) {
      btnHoldStartMs = millis();
      btnHoldHandled = false;
    } else if (!btnHoldHandled && (millis() - btnHoldStartMs >= 10000UL)) {
      btnHoldHandled = true;
      if (!debugModeActive) {
        enterDebugMode("TLACIDLO 10s");
      } else {
        exitDebugMode("TLACIDLO 10s");
      }
    }
  } else {
    btnHoldStartMs = 0;
    btnHoldHandled = false;
  }
}
// [AUDIT S2 + S3] Obsluha Class C downlinku (volá sa z loop() aj medzi Modbus čítaniami).
// Overené v RadioLib 8.0.0: getDownlinkClassC() aktualizuje NFCntDown/AFCntDown, ale NEvolá
// saveSessionBuffer() -> vynútime ho ručne, inak by po reštarte šlo zopakovať (replay) downlink.
bool classCReady = false;
void pollClassCDownlink() {
  if (!classCReady) return;
  size_t asyncLen = DL_BUF_SIZE;
  LoRaWANEvent_t asyncEvt = { 0 };
  int16_t dlSt = node.getDownlinkClassC(classCDlBuf, &asyncLen, &asyncEvt);
  if (dlSt > 0) {                      // RADIOLIB_LORAWAN_RX_BC (3) = platný downlink
    node.forceSaveSession();           // nové FCntDown -> sessBuf (storeS)
    framSaveNext(currentRelayMask);    // sessBuf -> FRAM PRED vykonaním príkazu
    if (asyncLen > 0 && asyncLen <= DL_BUF_SIZE) {
      processDownlink(classCDlBuf, asyncLen, asyncEvt.fPort);
    }
  }
}

void setup() {
  pinMode(FRAM_WP_PIN, OUTPUT);
  digitalWrite(FRAM_WP_PIN, HIGH);

  pinMode(BOARD_LED_PIN, OUTPUT);
  digitalWrite(BOARD_LED_PIN, LOW);
  pinMode(DIP_SW1_PIN, INPUT);
  pinMode(DIP_SW2_PIN, INPUT);
  pinMode(DIP_SW3_PIN, INPUT);
  pinMode(DIP_SW4_PIN, INPUT);
  pinMode(BTN_FFRST_PIN, INPUT);
  pinMode(HW_REV_PIN, INPUT_PULLUP);
  analogReadResolution(12);

  delayMicroseconds(50);
  isIndustryEdition = (digitalRead(HW_REV_PIN) == LOW);
  pinMode(HW_REV_PIN, INPUT);

  if (isIndustryEdition) {
    pinMode(IND_OE_PIN, OUTPUT);
    digitalWrite(IND_OE_PIN, HIGH);
    pinMode(IND_LATCH_PIN, OUTPUT);
    digitalWrite(IND_LATCH_PIN, LOW);
    SPI.setSCK(IND_SPI_SCK_PIN);
    SPI.setTX(IND_SPI_MOSI_PIN);
    SPI.begin();
  } else {
    for (uint8_t i = 0; i < 8; i++) {
      pinMode(RELAY_PINS[i], OUTPUT);
      digitalWrite(RELAY_PINS[i], LOW);
    }
  }

  coaxLossDb = (!digitalRead(DIP_SW1_PIN) ? 1 : 0) + (!digitalRead(DIP_SW2_PIN) ? 2 : 0) + (!digitalRead(DIP_SW3_PIN) ? 4 : 0);
  isOtaaMode = (digitalRead(DIP_SW4_PIN) == LOW);

  customEU868.powerMax = min((uint8_t)22, (uint8_t)(14 + coaxLossDb));

  deriveUniqueCredentialsAES128();

  bool btnPressedAtBoot = (digitalRead(BTN_FFRST_PIN) == LOW);

  Serial.begin(115200);
  Serial.setTimeout(200);
#ifdef DEBUG_SERIAL
  while (!Serial && millis() < 3000) delay(10);
#endif

  watchdog_enable(8000, 1);

  i2cBusRecovery(FRAM_SDA_PIN, FRAM_SCL_PIN);
  Wire.setSDA(FRAM_SDA_PIN);
  Wire.setSCL(FRAM_SCL_PIN);
  Wire.begin();
  Wire.setClock(400000);
  Wire.setTimeout(50);

  if (btnPressedAtBoot) {
    delay(2000);
    watchdog_update();
    if (digitalRead(BTN_FFRST_PIN) == LOW) {
      framFormatSessionOnly();
      btnHoldHandled = true;
    }
  }

  framReadPersist();
  uint8_t restoredRelays = 0x00;
  framLoadLatest(restoredRelays);

  framLoadNodeConfig();
  if (nodeCfg.customKeysValid == 1) {
    applyCustomKeysIfPresent(true, nodeCfg.customDevEUI, nodeCfg.customJoinEUI,
                             nodeCfg.customAppKey, nodeCfg.customDevAddr,
                             nodeCfg.customNwkSKey, nodeCfg.customAppSKey);
  }

#ifdef DEBUG_SERIAL
  DBG_PRINTF("\n=== RP2040-LoRa NODE (%s | %s | Coax +%u dB -> MaxTX %u dBm | DevEUI=%016llX) ===\n",
             isIndustryEdition ? "INDUSTRY" : "STANDARD",
             isOtaaMode ? "OTAA" : "ABP", coaxLossDb, customEU868.powerMax,
             (unsigned long long)derivedDevEUI);
#endif

  if (btnPressedAtBoot) {
    uint32_t tSer = millis();
    while (!Serial && millis() - tSer < 2500) delay(10);
    printProvisioningQR(isOtaaMode);
  }

  float bootVsys = measureVsysFiltered(32, true);
  if (bootVsys >= VSYS_BOOT_MIN_V) {  // [AUDIT P1]
#ifdef TEST_RELAYS_ON_BOOT
    if (!watchdog_caused_reboot()) {
      for (uint8_t i = 1; i <= 8; i++) {
        setSingleRelay(i, true);
        delay(180);
        watchdog_update();
        setSingleRelay(i, false);
        delay(80);
      }
    }
#endif
    setRelaysMask(restoredRelays);
    relaysPending = false;
  } else {
    powerHealthy = false;
    currentRelayMask = restoredRelays;
    relaysPending = true;
    DBG_PRINTF("[POWER WARN] Nizke napajanie pri starte (%.2f V) -> rele cakaju na >= %.2f V!\n", bootVsys, RELAY_VSYS_ON_MIN);
  }

  Serial1.setTX(RS485_TX_PIN);
  Serial1.setRX(RS485_RX_PIN);
  Serial1.begin(MODBUS_BAUDRATE);
  meter.begin(MODBUS_SLAVE_ID, Serial1);

  SPI1.setSCK(LORA_SCK_PIN);
  SPI1.setTX(LORA_MOSI_PIN);
  SPI1.setRX(LORA_MISO_PIN);
  SPI1.begin();

  ConfigLoRa_t loraCfg;
  loraCfg.frequency = RADIOLIB_UNIT_MEGA(868);

  int16_t radioState = RADIOLIB_ERR_UNKNOWN;
  for (uint8_t attempt = 0; attempt < 10; attempt++) {
    radioState = radio.begin(loraCfg);
    if (radioState == RADIOLIB_ERR_NONE) break;
    delay(300);
    watchdog_update();
  }
  if (radioState != RADIOLIB_ERR_NONE) {
    while (true) { tight_loop_contents(); }
  }
  radio.setRfSwitchPins(LORA_ANT_SW_PIN, RADIOLIB_NC);
  radio.setDio2AsRfSwitch(true);

  if (isOtaaMode) {
    node.beginOTAA(activeJoinEUI, derivedDevEUI, nullptr, derivedAppKey);
  } else {
    node.beginABP(derivedDevAddr, nullptr, nullptr, derivedNwkSKey, derivedAppSKey);
  }

  node.setDutyCycle(true);
  node.setCallbackStorePersistence(storeP);
  node.setCallbackRestorePersistence(restoreP);
  node.setCallbackStoreSession(storeS);
  node.setCallbackRestoreSession(restoreS);
  node.loadBuffers();

  bool sessionRestored = false;
  if (isOtaaMode) {
    uint32_t backoffMs = 30000UL;
    while (true) {
      checkDebugButton();
      checkSerialKeysCommand();
      watchdog_update();
      int16_t joinSt = node.activateOTAA();
      watchdog_update();
      if (joinSt == RADIOLIB_LORAWAN_NEW_SESSION || joinSt == RADIOLIB_LORAWAN_SESSION_RESTORED) {
        DBG_PRINTF("[OTAA] Aktivovane (%s), FCntUp=%lu\n",
                   joinSt == RADIOLIB_LORAWAN_SESSION_RESTORED ? "OBNOVENA RELACIA" : "NOVY JOIN",
                   (unsigned long)node.getFCntUp());
        if (joinSt == RADIOLIB_LORAWAN_NEW_SESSION) {
          framSaveNext(currentRelayMask);
        }
        sessionRestored = (joinSt == RADIOLIB_LORAWAN_SESSION_RESTORED);
        break;
      }
      DBG_PRINTF("[OTAA] Join zlyhal (%d), dalsi pokus za %lu s...\n", joinSt, (unsigned long)(backoffMs / 1000));
      uint32_t t0 = millis();
      while (millis() - t0 < backoffMs) {
        checkDebugButton();
        checkSerialKeysCommand();
        delay(50);
        watchdog_update();
      }
      backoffMs = min(1800000UL, backoffMs * 2);
    }
  } else {
    int16_t abpSt = node.activateABP();
    sessionRestored = (abpSt == RADIOLIB_LORAWAN_SESSION_RESTORED);
    DBG_PRINTF("[ABP] Aktivovane (%s), FCntUp=%lu\n",
               abpSt == RADIOLIB_LORAWAN_SESSION_RESTORED ? "OBNOVENA RELACIA" : "NOVA RELACIA",
               (unsigned long)node.getFCntUp());
  }

  // [AUDIT K2] Posun FCntUp pri KAŽDEJ obnovenej relácii (nielen pri poškodenom slote):
  // reset počas RX1/RX2 nezanechá poškodený slot, ale FCntUp už bol odvysielaný.
  if (sessionRestored || framCorruptedSlots > 0) {
    uint32_t oldFcnt = node.getFCntUp();
    uint32_t delta = FCNT_BOOT_RESERVE + (framCorruptedSlots > 0 ? ((uint32_t)framCorruptedSlots + 5UL) : 0UL);
    node.bumpFCntUp(delta);
    node.forceSaveSession();          // posun ihneď do sessBuf ...
    framSaveNext(currentRelayMask);   // ... a do FRAM (aj pri opakovanom resete bez uplinku)
    DBG_PRINTF("[FCNT RESERVE] Poskod. slotov=%u -> FCntUp posunuty z %lu na %lu\n",
               framCorruptedSlots, (unsigned long)oldFcnt, (unsigned long)node.getFCntUp());
  }

  node.setClass(RADIOLIB_LORAWAN_CLASS_C);
  classCReady = true;
  randomSeed(analogRead(VSYS_ADC_PIN) ^ micros() ^ node.getFCntUp());

  if (firstBootReading && nodeCfg.gpsValid == 1) {
    scheduleGpsSend(15000UL);  // Po prvom odpočte odošle statickú GPS polohu na FPort 11
  }
}

void loop() {
  watchdog_update();

  // 0a. Neblokujúce 10-sekundové podržanie tlačidla FFRST (GP28) pre prepínanie Ostrá <-> Debug
  checkDebugButton();

  // 0b. Spracovanie príkazov z USB Serial po znakoch (DIAG, KEYS, GPS, ADDKEYS, CLEARCFG)
  checkSerialKeysCommand();

  // 1. Odolný Power-Fail strážca (< 4.10 V = kritický pokles): vypne cievky, nastaví relaysPending a čaká na zotavenie
  float vsysFiltered = measureVsysFiltered(16, false);
  if (vsysFiltered < UV_CRITICAL_V && !isRadioTxActive) {
    if (++undervoltageHits >= 3) {
      if (!isIndustryEdition) {
        for (uint8_t i = 0; i < 8; i++) digitalWrite(RELAY_PINS[i], LOW);
      }
      relaysPending = true;
      if (undervoltageHits == 3) {
        framSaveNext(currentRelayMask);
      }
      // [AUDIT V2] Čakanie s časovým limitom (napätie môže zostať v pásme 4.10–4.50 V)
      uint32_t uvT0 = millis();
      float vWait = measureVsysFiltered(16, false);
      while (vWait < UV_RECOVER_V && (millis() - uvT0) < UV_WAIT_TIMEOUT_MS) {
        watchdog_update();
        delay(250);
        vWait = measureVsysFiltered(16, false);
      }
      static bool uvReported = false;
      if (vWait >= UV_RECOVER_V) {
        uvReported = false;
      } else {
        powerHealthy = false;
        if (!uvReported) {
          uvReported = true;
          queueError(0x20, (uint8_t)constrain((int)roundf(vWait * 10.0f), 0, 255));
        }
        DBG_PRINTF("[POWER WARN] VSYS sa nezotavilo za %lu s (%.2f V)\n", UV_WAIT_TIMEOUT_MS / 1000UL, vWait);
      }
      vsysFiltered = vWait;  // aktuálna hodnota pre krok 1b (nie hodnota spred čakania)
      undervoltageHits = 0;
    }
  } else {
    undervoltageHits = 0;
  }

  // 1b. Zopnutie odložených relé po zotavení napájania VSYS >= 4.58 V
  if (relaysPending && vsysFiltered >= RELAY_VSYS_ON_MIN) {
    setRelaysMask(currentRelayMask);
    relaysPending = false;
    DBG_PRINTLN("[POWER OK] Napajanie zotavene -> odlozene rele zopnute!");
  }

  // 2. Spracovanie prichádzajúcich Class C downlinkov v reálnom čase (iba z FPort 1)
  pollClassCDownlink();

  // 3. Odložené potvrdenie stavu relé / diagnostiky na FPort 4
  if (pendingStatusAck && (int32_t)(millis() - statusAckDueMs) >= 0) {
    pendingStatusAck = false;
    if (!sendStatusReportFPort4()) {
      scheduleStatusAck(5000UL);
    }
  }

  // 3b. Odložené odoslanie GPS polohy na FPort 11 (po štarte, raz za 24 h alebo na D002)
  if (pendingGpsSend && (int32_t)(millis() - gpsSendDueMs) >= 0 && node.timeUntilUplink() == 0) {
    pendingGpsSend = false;
    if (!sendGpsLocationFPort11()) {
      scheduleGpsSend(15000UL);
    }
  }

  // 4. Pravidelný odpočet (má prioritu pred frontou chýb a čaká na voľný Duty Cycle)
  if ((firstBootReading || (millis() - lastUplinkMs >= UPLINK_INTERVAL_MS)) && node.timeUntilUplink() == 0) {
    firstBootReading = false;
    lastUplinkMs = millis();

    bool runDailyDiag = (++dailyDiagCounter >= DAILY_DIAG_CYCLES);
    if (runDailyDiag) dailyDiagCounter = 0;

    // [AUDIT P1] Zdravie napájania sa vyhodnocuje pri KAŽDOM odpočte (nie raz za 24 h),
    // inak by krátky pokles poslal všetky odpočty na FPort 10 na celý deň.
    // Chybový report 0x20/0x21 sa naďalej posiela len pri dennej diagnostike.
    float vMin = measureVsysFiltered(32, true);
    uint8_t vDeci = (uint8_t)constrain((int)roundf(vMin * 10.0f), 0, 255);
    if (vMin < VSYS_WARN_LOW_V) {
      powerHealthy = false;
      if (runDailyDiag) queueError(0x20, vDeci);
    } else if (vMin > 5.40f) {
      powerHealthy = false;
      if (runDailyDiag) queueError(0x21, vDeci);
    } else if (vMin >= VSYS_OK_LOW_V && vMin <= 5.32f) {
      powerHealthy = true;
    }

    // Kontrola FRAM a GPS reportu (raz za 24 hodín)
    if (runDailyDiag) {
      if (!framHealthy) {
        queueError(lastErrorCode != 0 ? lastErrorCode : 0x10, 0x00);
      }

      if (nodeCfg.gpsValid == 1) {
        scheduleGpsSend(15000UL);
      }
    }

    // Čítanie elektromera RS485 -> minimálny 4 B paket (Float32 total_kwh) na FPort 1 alebo FPort 10
    float kwh = 0.0f, powerW = 0.0f, cosPhi = 1.0f;
    uint8_t errCode = 0, subCode = 0;

    if (readMeterData(kwh, powerW, cosPhi, errCode, subCode)) {
      if (fabsf(powerW) > POWER_MIN_FOR_ALARM_W && fabsf(cosPhi) < COSPHI_ALARM_THRESHOLD) {
        cosPhiHealthy = false;
        lastErrorCode = 0x30;
        if (runDailyDiag) {
          uint8_t cosPct = (uint8_t)constrain((int)roundf(fabsf(cosPhi) * 100.0f), 0, 100);
          queueError(0x30, cosPct);
        }
      } else {
        cosPhiHealthy = true;
        if (framHealthy && powerHealthy) {
          lastErrorCode = 0x00;
        }
      }
      uint8_t payload[4];
      encodeFloat32BE(kwh, payload);
      uint8_t targetPort = (framHealthy && powerHealthy && cosPhiHealthy && !debugModeActive) ? FPORT_NORMAL_DATA : FPORT_DEGRADED_DATA;
      sendUplinkWithDownlinkCheck(payload, sizeof(payload), targetPort);
    } else {
      queueError(errCode, subCode);
    }
  }
  // 5. Postupné odosielanie diagnostických chýb z fronty až po uvoľnení Duty Cycle
  if (errN > 0 && node.timeUntilUplink() == 0) {
    errN--;
    sendErrorReportFPort3(errQ[errN][0], errQ[errN][1]);
  }
  delay(20);
}
