#pragma once
#include <stdint.h>

struct WebStatus {
  const char *state;
  int16_t current;
  int16_t target;
  bool confirmed;
};

using WebReader = bool (*)(WebStatus &);
using WebSetter = bool (*)(const char *);

void initWeb(WebReader reader, WebSetter setter);
void requestWebWindow();
void logWebStatus();
void serviceWeb();
const char *webPassword();
