#pragma once
#include <stdint.h>

class RoomSensor {
 public:
  void begin();
  bool poll();
  bool valid = false;
  int16_t value = 0;
  uint32_t measuredAt = 0;
 private:
  bool fail();
  bool pending = false, calibrated = false;
  uint32_t next = 0, started = 0;
};
