// ============================================================================
// ZÁLOŽKA 02: STAVOVÉ PRÍZNAKY A OVLÁDANIE 8 RELÉ (STANDARD AJ INDUSTRY)
// ============================================================================
bool     isIndustryEdition = false;
bool     isOtaaMode        = false;
uint8_t  coaxLossDb        = 0;

uint8_t  currentRelayMask  = 0x00;
bool     relaysPending     = false;   // true = relé čakajú na zopnutie po zotavení napájania >= 4.58 V
bool     framHealthy       = false;
bool     powerHealthy      = true;
bool     cosPhiHealthy     = true;
bool     lastMeterReadOk   = false;
uint8_t  lastErrorCode     = 0x00;
float    lastVsysMin       = 5.00f;
float    lastPowerW        = 0.0f;
float    lastCosPhi        = 1.00f;
volatile bool isRadioTxActive = false;
// Bistabilné relé Omron G6KU-2F-Y 3VDC (jedna cievka) cez SPI0 + 2× 74HC595 + 4× dvojitý H-mostík TC1508S
void pulseBistableRelays(uint8_t targetMask) {
  SPI.beginTransaction(SPISettings(1000000, MSBFIRST, SPI_MODE0));

  // 1. Najprv vyčistíme posuvné registre 74HC595 na 0x0000 AŽ POTOM povolíme výstupy /OE!
  digitalWrite(IND_OE_PIN, HIGH);
  digitalWrite(IND_LATCH_PIN, LOW);
  SPI.transfer16(0x0000);
  digitalWrite(IND_LATCH_PIN, HIGH);
  digitalWrite(IND_OE_PIN, LOW);

  // 2. Postupné preklopenie po 1 relé (20 ms impulz -> špičkový prúd max. ~35 mA)
  for (uint8_t i = 0; i < 8; i++) {
    bool wantOn = (targetMask & (1 << i)) != 0;
    uint16_t shiftWord = wantOn ? (1U << (i * 2)) : (1U << (i * 2 + 1));

    digitalWrite(IND_LATCH_PIN, LOW);
    SPI.transfer16(shiftWord);
    digitalWrite(IND_LATCH_PIN, HIGH);

    delay(20);

    digitalWrite(IND_LATCH_PIN, LOW);
    SPI.transfer16(0x0000);
    digitalWrite(IND_LATCH_PIN, HIGH);
  }

  // 3. Bezpečné uzamknutie výstupov 74HC595 (/OE HIGH)
  digitalWrite(IND_OE_PIN, HIGH);
  SPI.endTransaction();
}

void setRelaysMask(uint8_t newMask) {
  currentRelayMask = newMask;
  if (isIndustryEdition) {
    pulseBistableRelays(newMask);
  } else {
    for (uint8_t i = 0; i < 8; i++) {
      digitalWrite(RELAY_PINS[i], (newMask & (1 << i)) ? HIGH : LOW);
    }
  }
}

void setSingleRelay(uint8_t relayIndex1to8, bool turnOn) {
  if (relayIndex1to8 < 1 || relayIndex1to8 > 8) return;
  uint8_t bitMask = (1 << (relayIndex1to8 - 1));
  uint8_t nextMask = turnOn ? (currentRelayMask | bitMask) : (currentRelayMask & ~bitMask);
  setRelaysMask(nextMask);
}
