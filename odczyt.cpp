#include <Arduino.h>
#include <Wire.h>
#include "odczyt.h"

namespace {
constexpr uint8_t address = 0x38;
bool command(uint8_t a, uint8_t b, uint8_t c) {
  Wire.beginTransmission(address);
  Wire.write(a); Wire.write(b); Wire.write(c);
  return Wire.endTransmission() == 0;
}
uint8_t checksum(const uint8_t *bytes) {
  uint8_t crc = 0xff;
  for (int i = 0; i < 6; ++i) {
    crc ^= bytes[i];
    for (int j = 0; j < 8; ++j) crc = (crc << 1) ^ ((crc & 0x80) ? 0x31 : 0);
  }
  return crc;
}
}

void RoomSensor::begin() {
  Wire.begin(2, 3, 100000);
  Wire.setTimeOut(30);
  next = millis() + 100;
}

bool RoomSensor::poll() {
  uint32_t now = millis();
  if (int32_t(now - next) < 0) return false;
  next = now + 5000;
  if (!pending) {
    if (!calibrated) {
      if (Wire.requestFrom(address, uint8_t(1)) != 1) return fail();
      int status = Wire.read();
      if (!(status & 8)) {
        if (!command(0xbe, 8, 0)) return fail();
        return false;
      }
      calibrated = true;
    }
    if (!command(0xac, 0x33, 0)) return fail();
    pending = true;
    started = now;
    next = now + 85;
    return false;
  }
  if (Wire.requestFrom(address, uint8_t(7)) != 7) return fail();
  uint8_t bytes[7];
  for (auto &byte : bytes) byte = Wire.read();
  if (bytes[0] & 0x80) {
    if (now - started >= 250) return fail();
    next = now + 15;
    return false;
  }
  if (!(bytes[0] & 8) || checksum(bytes) != bytes[6]) return fail();
  uint32_t raw = (uint32_t(bytes[3] & 15) << 16) | (uint32_t(bytes[4]) << 8) | bytes[5];
  int32_t result = int32_t((raw * 20000ULL + 524288) >> 20) - 5000;
  if (result < -4000 || result > 8500) return fail();
  value = result;
  measuredAt = now;
  pending = false;
  valid = true;
  return true;
}

bool RoomSensor::fail() {
  pending = calibrated = valid = false;
  return true;
}
