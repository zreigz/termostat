#include <Arduino.h>
#include <SPI.h>
#include <Adafruit_ST7789.h>
#include <esp_zigbee_core.h>
#include <zdo/esp_zigbee_zdo_command.h>

#if !defined(CONFIG_IDF_TARGET_ESP32C5) || !defined(ZIGBEE_MODE_ED)
#error "Wybierz ESP32C5 Dev Module i Zigbee ED (end device)."
#endif

// Waveshare ESP32-C5-LCD-1.47-M: LCD i karta microSD dzielą magistralę SPI.
constexpr int lcdClock = 7, lcdMosi = 6, sdMiso = 5, sdCs = 4;
constexpr int lcdCs = 23, lcdDc = 24, lcdReset = 26, backlight = 10;
Adafruit_ST7789 lcd(&SPI, lcdCs, lcdDc, lcdReset);

struct Network {
  uint16_t panId;
  uint8_t channel;
  bool permitJoining;
};

// Liczba wyników przekazywana przez SDK jest 8-bitowa.
Network networks[UINT8_MAX];
unsigned networkCount = 0;
constexpr unsigned rowsPerPage = 4;
constexpr uint32_t pageTimeMs = 4500;
constexpr uint32_t scanIntervalMs = 20000;

void drawHeader() {
  lcd.fillScreen(ST77XX_BLACK);
  lcd.setTextSize(2);
  lcd.setTextColor(ST77XX_CYAN);
  lcd.setCursor(8, 8);
  lcd.print("Skaner Zigbee");
  lcd.drawFastHLine(8, 31, 304, ST77XX_BLUE);
  lcd.setTextColor(ST77XX_WHITE);
}

void showStatus(const char *message) {
  drawHeader();
  lcd.setCursor(8, 70);
  lcd.print(message);
  Serial.println(message);
}

void showPage(uint8_t page) {
  drawHeader();
  lcd.setCursor(8, 40);
  lcd.print("Kanal   PAN ID   Parowanie");
  unsigned start = page * rowsPerPage;
  for (unsigned i = start; i < networkCount && i < start + rowsPerPage; ++i) {
    const Network &network = networks[i];
    int y = 65 + 21 * (i - start);
    lcd.setCursor(8, y);
    lcd.printf("%2u", network.channel);
    lcd.setCursor(104, y);
    lcd.printf("0x%04X", network.panId);
    lcd.setCursor(212, y);
    lcd.print(network.permitJoining ? "otwarte" : "zamkn.");
  }
  unsigned pages = (networkCount + rowsPerPage - 1) / rowsPerPage;
  lcd.setTextSize(1);
  lcd.setCursor(8, 156);
  lcd.printf("Wykryte sieci: %u     Strona %u/%u", networkCount, page + 1, pages);
  if (page + 1u < pages) {
    esp_zb_scheduler_alarm(showPage, page + 1, pageTimeMs);
  }
}

void startScan(uint8_t unused);

void scanComplete(esp_zb_zdp_status_t status, uint8_t count, esp_zb_network_descriptor_t *found) {
  uint32_t nextScanMs = scanIntervalMs;
  if (status != ESP_ZB_ZDP_STATUS_SUCCESS || (count > 0 && found == nullptr)) {
    showStatus("Blad skanu - ponowie");
    Serial.printf("Kod Zigbee: 0x%02X\n", status);
  } else if (count == 0) {
    showStatus("Brak sieci w zasiegu");
  } else {
    networkCount = count;
    for (unsigned i = 0; i < networkCount; ++i) {
      networks[i] = {found[i].short_pan_id, found[i].logic_channel, bool(found[i].permit_joining)};
      Serial.printf("Kanal %u  PAN ID 0x%04X  parowanie %s\n", networks[i].channel,
                    networks[i].panId, networks[i].permitJoining ? "otwarte" : "zamkniete");
    }
    showPage(0);
    unsigned pages = (networkCount + rowsPerPage - 1) / rowsPerPage;
    nextScanMs = max(scanIntervalMs, pages * pageTimeMs);
  }
  esp_zb_scheduler_alarm(startScan, 0, nextScanMs);
}

void startScan(uint8_t unused) {
  showStatus("Skanowanie kanalow 11-26");
  esp_zb_zdo_active_scan_request(ESP_ZB_TRANSCEIVER_ALL_CHANNELS_MASK, 4, scanComplete);
}

void esp_zb_app_signal_handler(esp_zb_app_signal_t *signal) {
  switch (*signal->p_app_signal) {
    case ESP_ZB_ZDO_SIGNAL_SKIP_STARTUP:
      if (esp_zb_bdb_start_top_level_commissioning(ESP_ZB_BDB_MODE_INITIALIZATION) != ESP_OK) {
        showStatus("Blad inicjalizacji Zigbee");
      }
      break;
    case ESP_ZB_BDB_SIGNAL_DEVICE_FIRST_START:
    case ESP_ZB_BDB_SIGNAL_DEVICE_REBOOT:
      if (signal->esp_err_status == ESP_OK) {
        startScan(0);
      } else {
        showStatus("Blad startu Zigbee");
        Serial.println(esp_err_to_name(signal->esp_err_status));
      }
      break;
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(backlight, OUTPUT);
  digitalWrite(backlight, LOW);
  pinMode(sdCs, OUTPUT);
  digitalWrite(sdCs, HIGH);
  SPI.begin(lcdClock, sdMiso, lcdMosi, lcdCs);
  lcd.init(172, 320);
  lcd.setRotation(1);
  lcd.setTextWrap(false);
  showStatus("Uruchamianie radia...");
  digitalWrite(backlight, HIGH);

  esp_zb_platform_config_t platform = {};
  platform.radio_config.radio_mode = ZB_RADIO_MODE_NATIVE;
  platform.host_config.host_connection_mode = ZB_HOST_CONNECTION_MODE_NONE;
  if (esp_zb_platform_config(&platform) != ESP_OK) {
    showStatus("Blad konfiguracji radia");
    return;
  }
  esp_zb_cfg_t config = {};
  config.esp_zb_role = ESP_ZB_DEVICE_TYPE_ED;
  config.nwk_cfg.zed_cfg.ed_timeout = ESP_ZB_ED_AGING_TIMEOUT_64MIN;
  config.nwk_cfg.zed_cfg.keep_alive = 3000;
  esp_zb_init(&config);
  // Tylko inicjalizacja i wyszukiwanie. Firmware nie uruchamia network steering.
  if (esp_zb_start(false) != ESP_OK) {
    showStatus("Blad startu radia");
    return;
  }
  esp_zb_stack_main_loop();
}

void loop() {
  delay(1000);
}
