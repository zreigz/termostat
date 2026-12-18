#include <Arduino.h>
#include <stdarg.h>
#include "diagnostyka.h"

namespace {
constexpr unsigned capacity = 128;
struct Entry {
  uint32_t ms;
  char message[176];
};
Entry history[capacity];
uint32_t newest = 0;
portMUX_TYPE logMux = portMUX_INITIALIZER_UNLOCKED;
uint32_t nextToSend = 1;
bool usbInput = false;
uint32_t lastInput = 0;
char output[220];
size_t position = 0, length = 0;

bool prepareLine() {
  Entry entry;
  uint32_t seq = nextToSend;
  portENTER_CRITICAL(&logMux);
  uint32_t oldest = newest > capacity ? newest - capacity + 1 : 1;
  bool available = seq >= oldest && seq <= newest;
  if (available) entry = history[(seq - 1) % capacity];
  portEXIT_CRITICAL(&logMux);
  if (seq < oldest) {
    length = snprintf(output, sizeof(output), "log.gap missed=%lu next_seq=%lu\r\n",
                      (unsigned long)(oldest - seq), (unsigned long)oldest);
    nextToSend = oldest;
  } else if (available) {
    length = snprintf(output, sizeof(output), "#%lu t=%lums %s\r\n",
                      (unsigned long)seq, (unsigned long)entry.ms, entry.message);
    ++nextToSend;
  } else {
    return false;
  }
  position = 0;
  return true;
}
}

void logEvent(const char *event, const char *format, ...) {
  Entry entry{};
  entry.ms = millis();
  int prefix = snprintf(entry.message, sizeof(entry.message), "%s ", event);
  if (prefix < 0 || (size_t)prefix >= sizeof(entry.message)) return;
  va_list args;
  va_start(args, format);
  int size = vsnprintf(entry.message + prefix, sizeof(entry.message) - prefix, format, args);
  va_end(args);
  if (size >= (int)sizeof(entry.message) - prefix) {
    memcpy(entry.message + sizeof(entry.message) - 4, "...", 4);
  }
  portENTER_CRITICAL(&logMux);
  history[newest % capacity] = entry;
  ++newest;
  portEXIT_CRITICAL(&logMux);
}

void replayLog() {
  portENTER_CRITICAL(&logMux);
  nextToSend = newest > capacity ? newest - capacity + 1 : 1;
  portEXIT_CRITICAL(&logMux);
  position = 0;
  length = snprintf(output, sizeof(output), "\r\nlog.replay first_seq=%lu capacity=%u\r\n",
                    (unsigned long)nextToSend, capacity);
}

void noteUsbInput() {
  usbInput = true;
  lastInput = millis();
}

void serviceLog() {
  if (millis() - lastInput >= 5000) usbInput = false;
  if (!Serial && !usbInput) return;
  for (int i = 0; i < 8; ++i) {
    int room = Serial.availableForWrite();
    if (room <= 0 || (position == length && !prepareLine())) return;
    size_t chunk = min((size_t)room, length - position);
    size_t sent = Serial.write((const uint8_t *)output + position, chunk);
    if (!sent) return;
    position += sent;
  }
}
