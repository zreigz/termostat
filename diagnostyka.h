#pragma once

// Wywoływane także z zadania Zigbee. Wysyłką przez USB zajmuje się loop().
void logEvent(const char *event, const char *format, ...) __attribute__((format(printf, 2, 3)));
void noteUsbInput();
void serviceLog();
void replayLog();
