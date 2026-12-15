# Termostat • pierwsza próba radiowa

Projekt dla Waveshare ESP32-C5-LCD-1.47-M (SKU 34960) sprawdza widoczność sieci Zigbee w miejscu, w którym ma pracować termostat. Wyniki widać na wbudowanym wyświetlaczu ST7789. Do uruchomienia wystarczy płytka i przewód USB-C z transmisją danych.

## Wgranie przez Arduino IDE

1. W preferencjach Arduino IDE dodaj adres pakietu płytek Espressif: `https://espressif.github.io/arduino-esp32/package_esp32_index.json`. W menedżerze płytek zainstaluj **esp32 by Espressif Systems 3.3.7**.
2. W menedżerze bibliotek zainstaluj **Adafruit ST7735 and ST7789 Library 1.11.0**, **Adafruit GFX Library 1.12.6** i **Adafruit BusIO 1.17.4**.
3. Otwórz `termostat.ino`. W menu **Narzędzia** wybierz płytkę **ESP32C5 Dev Module**, pamięć flash **4 MB**, **Zigbee Mode → Zigbee ED (end device)**, **Partition Scheme → Zigbee 4MB with spiffs** i **USB CDC On Boot → Enabled**.
4. Podłącz płytkę, wybierz jej port USB i kliknij **Wgraj**. Wbudowany ekran działa także przy zasilaniu z ładowarki USB. Opcjonalny monitor portu szeregowego używa prędkości **115200**.

## Pierwszy pomiar

Zostaw Navilink 128 sparowany z odbiornikiem przy pompie. Po włączeniu płytka skanuje kanały 11–26. Na ekranie pokazuje kanał, krótki identyfikator sieci (PAN ID) i informację, czy sieć przyjmuje nowe urządzenia. Przy większej liczbie wyników strony zmieniają się automatycznie. Skan powtarza się po 20 sekundach lub po pokazaniu wszystkich stron.

Jeśli ekran diagnostyczny Navilinka pokazuje kanał i PAN ID, porównaj oba pola z tym samym wierszem na LCD. Sieć z zamkniętym parowaniem również może się pojawić. Rozpoznanie sieci jest pierwszym etapem. Sprawdzenie parowania, przekazania temperatury i sterowania ogrzewaniem wymaga kolejnej wersji firmware oraz testów z odbiornikiem Atlantic.

Parametry LCD i przypisanie GPIO pochodzą z [dokumentacji płytki Waveshare](https://docs.waveshare.com/ESP32-C5-LCD-1.47). Skanowanie korzysta z [funkcji wykrywania sieci Espressif](https://docs.espressif.com/projects/esp-zigbee-sdk/en/release-v1.0/esp32c5/api-reference/zdo/esp_zigbee_zdo_command.html).
