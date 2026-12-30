// ============================================================================
// ZÁLOŽKA 04: DIAGNOSTIKA NAPÁJANIA (GP27) A ČÍTANIE RS485 MODBUS ZARIADENIA
// ============================================================================
// [AUDIT S3] Obsluha Class C downlinku medzi blokujúcimi Modbus transakciami (definované v záložke 05)
void pollClassCDownlink();

float measureVsysFiltered(uint8_t samples = 32, bool returnMin = true) {
  float min1 = 99.0f, min2 = 99.0f;
  float sum  = 0.0f;

  for (uint8_t i = 0; i < samples; i++) {
    float v = (analogRead(VSYS_ADC_PIN) / 4095.0f) * 3.30f * 2.0f;
    sum += v;
    if (v < min1) {
      min2 = min1;
      min1 = v;
    } else if (v < min2) {
      min2 = v;
    }
    delayMicroseconds(20);
  }
  float filtered = returnMin ? min2 : (sum / (float)samples);
  lastVsysMin = filtered;
  return filtered;
}

float decodeModbusFloat32(uint16_t reg0, uint16_t reg1) {
  uint32_t raw = MODBUS_FLOAT_WORD_SWAP ? (((uint32_t)reg1 << 16) | reg0)
                                        : (((uint32_t)reg0 << 16) | reg1);
  float val;
  memcpy(&val, &raw, sizeof(float));
  return val;
}

bool readMeterData(float& outKwh, float& outPowerW, float& outCosPhi, uint8_t& outErrCode, uint8_t& outSubCode) {
  outErrCode = 0x00;
  outSubCode = 0x00;

#if defined(CITANIE_SIMULACIA)
  outKwh    = 77.77f;
  outPowerW = 1250.0f;
  outCosPhi = 0.96f;
  lastPowerW      = outPowerW;
  lastCosPhi      = outCosPhi;
  lastMeterReadOk = true;
  return true;

#elif defined(CITANIE_IEEE754)
  watchdog_update();
  uint8_t res = meter.readInputRegisters(MODBUS_REG_KWH, 2);
  watchdog_update();
  if (res != meter.ku8MBSuccess) {
    lastMeterReadOk = false;
    if (res == meter.ku8MBResponseTimedOut) {
      outErrCode = 0x01; outSubCode = res;
    } else if (res <= 0x04) {
      outErrCode = 0x03; outSubCode = res;
    } else {
      outErrCode = 0x02; outSubCode = res;
    }
    lastErrorCode = outErrCode;
    return false;
  }
  outKwh = decodeModbusFloat32(meter.getResponseBuffer(0), meter.getResponseBuffer(1));
  if (isnan(outKwh) || isinf(outKwh) || outKwh < 0.0f || outKwh > 100000000.0f) {
    lastMeterReadOk = false;
    outErrCode = 0x04; outSubCode = 0x00;
    lastErrorCode = outErrCode;
    return false;
  }

  outPowerW = 0.0f;
  outCosPhi = 1.0f;
  pollClassCDownlink();
  if (meter.readInputRegisters(MODBUS_REG_POWER, 2) == meter.ku8MBSuccess) {
    float p = decodeModbusFloat32(meter.getResponseBuffer(0), meter.getResponseBuffer(1));
    if (!isnan(p) && !isinf(p)) outPowerW = p;
  }
  pollClassCDownlink();
  if (meter.readInputRegisters(MODBUS_REG_COSPHI, 2) == meter.ku8MBSuccess) {
    float c = decodeModbusFloat32(meter.getResponseBuffer(0), meter.getResponseBuffer(1));
    if (!isnan(c) && !isinf(c) && c >= -1.0f && c <= 1.0f) outCosPhi = c;
  }
  watchdog_update();
  lastPowerW      = outPowerW;
  lastCosPhi      = outCosPhi;
  lastMeterReadOk = true;
  return true;

#elif defined(CITANIE_VZOREC)
  watchdog_update();
  uint8_t res = meter.readHoldingRegisters(MODBUS_REG_KWH_FORMULA, 3);
  watchdog_update();
  if (res != meter.ku8MBSuccess) {
    lastMeterReadOk = false;
    outErrCode = (res == meter.ku8MBResponseTimedOut) ? 0x01 : ((res <= 0x04) ? 0x03 : 0x02);
    outSubCode = res;
    lastErrorCode = outErrCode;
    return false;
  }
  uint32_t r0 = meter.getResponseBuffer(0);
  uint32_t r1 = meter.getResponseBuffer(1);
  uint32_t r2 = meter.getResponseBuffer(2);
  uint32_t rawImp = (r0 * 65536UL) + (r1 * 256UL) + r2;
  outKwh    = (float)rawImp / 10.0f;
  outPowerW = 0.0f;
  outCosPhi = 1.0f;
  lastPowerW      = outPowerW;
  lastCosPhi      = outCosPhi;
  lastMeterReadOk = true;
  return true;
#endif
}
