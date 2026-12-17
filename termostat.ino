#include <Arduino.h>
#include <SPI.h>
#include <Adafruit_ST7789.h>
#include <esp_system.h>
#include <esp_zigbee.h>
#include <ezbee/zha.h>
#include <ezbee/zcl/cluster/basic_desc.h>
#include "diagnostyka.h"
#include "odczyt.h"

#if !defined(CONFIG_IDF_TARGET_ESP32C5) || !defined(ZIGBEE_MODE_ED)
#error "Wybierz ESP32C5 Dev Module i Zigbee ED (end device)."
#endif

constexpr int lcdClock = 7, lcdMosi = 6, sdMiso = 5, sdCs = 4;
constexpr int lcdCs = 23, lcdDc = 24, lcdReset = 26, backlight = 10, bootPin = 28;
constexpr uint32_t allChannels = 0x07fff800, scanInterval = 20000, pageInterval = 4500;
Adafruit_ST7789 lcd(&SPI, lcdCs, lcdDc, lcdReset);

enum Phase { STARTING, SCANNING, BROWSE, PICK, JOINING, JOINED, RESTORED, FAILED, LOST, FAULT };
const char *const phaseNames[] = {"starting","scanning","browse","pick","joining","joined","restored","failed","lost","fault"};
struct Network {
  ezb_extpanid_t ext;
  uint16_t pan;
  uint8_t channel;
  bool open;
};
struct Screen {
  char title[27], line[27], detail[48], footer[52];
};
constexpr unsigned maxNetworks = 128;
Network networks[maxNetworks], target{}, actual{};
unsigned count = 0, selected = 0, scanId = 0, attempt = 0;
uint32_t startedAt = 0, scannedAt = 0, pageAt = 0;
Phase phase = STARTING;
bool wantPick = false, dirty = true, stackRunning = false, overdue = false;
char lastError[48]{};
const char *firmwareId = "termostat-usb-1";

void setPhase(Phase next);
void makeScreen(Screen &s);
void drawScreen(const Screen &s);

void setPhase(Phase next) {
  logEvent("state", "from=%s to=%s scan=%u attempt=%u", phaseNames[phase], phaseNames[next], scanId, attempt);
  phase = next;
  startedAt = millis();
  overdue = false;
  dirty = true;
}

void extText(const ezb_extpanid_t &id, char *out) {
  for (unsigned i = 0; i < 8; ++i) snprintf(out + 2*i, 3, "%02X", id.u8[7-i]);
}

const char *bdbName(unsigned value) {
  switch (value) {
    case EZB_BDB_STATUS_SUCCESS: return "SUCCESS";
    case EZB_BDB_STATUS_IN_PROGRESS: return "IN_PROGRESS";
    case EZB_BDB_STATUS_NO_NETWORK: return "NO_NETWORK";
    case EZB_BDB_STATUS_TCLK_EX_FAILURE: return "TCLK_EX_FAILURE";
    case EZB_BDB_STATUS_NOT_PERMITTED: return "NOT_PERMITTED";
    case EZB_BDB_STATUS_TARGET_FAILURE: return "TARGET_FAILURE";
    case EZB_BDB_STATUS_CANCELLED: return "CANCELLED";
    case EZB_BDB_STATUS_ON_A_NETWORK: return "ON_A_NETWORK";
    case EZB_BDB_STATUS_NOT_ON_A_NETWORK: return "NOT_ON_A_NETWORK";
    case EZB_BDB_STATUS_DEV_ANNCE_SEND_FAILURE: return "DEV_ANNCE_SEND_FAILURE";
    default: return "OTHER";
  }
}

void fail(const char *step, int code, bool fatal) {
  snprintf(lastError, sizeof(lastError), "%s (0x%X)", step, (unsigned)code);
  logEvent("error", "step=%s code=0x%X attempt=%u scan=%u", step, (unsigned)code, attempt, scanId);
  setPhase(fatal ? FAULT : FAILED);
}

void scanResult(ezb_nwk_active_scan_result_t *r, void *) {
  if (phase != SCANNING) return;
  if (!r) {
    selected = 0;
    pageAt = scannedAt = millis();
    logEvent("scan.end", "scan=%u networks=%u elapsed_ms=%lu", scanId, count, (unsigned long)(scannedAt - startedAt));
    setPhase(wantPick ? PICK : BROWSE);
    return;
  }
  char ext[17];
  extText(r->extpanid, ext);
  logEvent("scan.beacon", "scan=%u ext=%s pan=%04X ch=%u src=%04X permit=%u ed_capacity=%u rssi=%d lqi=%u profile=%u version=%u",
           scanId, ext, r->panid, r->channel_number, r->shortaddr, r->permit_join, r->enddev_capacity,
           r->rssi, r->lqa, r->stack_profile, r->protocol_version);
  for (unsigned i = 0; i < count; ++i) {
    if (!memcmp(networks[i].ext.u8, r->extpanid.u8, 8)) {
      if (r->permit_join) networks[i] = {r->extpanid, r->panid, r->channel_number, true};
      return;
    }
  }
  if (count < maxNetworks) networks[count++] = {r->extpanid, r->panid, r->channel_number, bool(r->permit_join)};
  else logEvent("scan.limit", "scan=%u capacity=%u", scanId, maxNetworks);
}

void scan(bool manual) {
  if (phase == SCANNING) {
    if (manual) wantPick = true;
    logEvent("scan.pending", "scan=%u select_after=%u", scanId, wantPick);
    return;
  }
  if (phase != BROWSE && phase != PICK && phase != FAILED) {
    logEvent("scan.refused", "state=%s", phaseNames[phase]);
    return;
  }
  wantPick = manual;
  count = selected = 0;
  ++scanId;
  setPhase(SCANNING);
  ezb_nwk_scan_req_t req{};
  req.scan_type = EZB_NWK_SCAN_TYPE_ACTIVE;
  req.scan_duration = 4;
  req.scan_channels = allChannels;
  req.active_scan_cb = scanResult;
  logEvent("scan.begin", "scan=%u channels=11-26 manual=%u", scanId, manual);
  ezb_err_t err = ezb_nwk_scan(&req);
  if (err != EZB_ERR_NONE) fail("scan.request", err, false);
}

void joinSelected(const char *source) {
  if ((phase != PICK && phase != BROWSE) || selected >= count || !networks[selected].open) {
    logEvent("pair.refused", "source=%s state=%s reason=no_open_selection", source, phaseNames[phase]);
    return;
  }
  const uint8_t reserved[8] = {};
  if (!memcmp(networks[selected].ext.u8, reserved, 8)) {
    logEvent("pair.refused", "reason=unspecified_ext");
    return;
  }
  if (!ezb_bdb_is_factory_new()) {
    logEvent("pair.refused", "reason=already_commissioned");
    return;
  }
  target = networks[selected];
  char ext[17];
  extText(target.ext, ext);
  ++attempt;
  logEvent("pair.begin", "attempt=%u source=%s scan=%u ext=%s pan=%04X ch=%u", attempt, source, scanId, ext, target.pan, target.channel);
  // ApsUseExtendedPANID wskazuje konkretną sieć przy standardowym dołączaniu BDB.
  ezb_set_use_extended_panid(&target.ext);
  setPhase(JOINING);
  ezb_err_t err = ezb_bdb_start_top_level_commissioning(EZB_BDB_MODE_NETWORK_STEERING);
  if (err != EZB_ERR_NONE) fail("pair.request", err, false);
}

void readNetwork() {
  ezb_get_extended_panid(&actual.ext);
  actual.pan = ezb_get_panid();
  actual.channel = ezb_get_current_channel();
  char ext[17];
  extText(actual.ext, ext);
  logEvent("network.info", "attempt=%u ext=%s pan=%04X ch=%u local=%04X",
           attempt, ext, actual.pan, actual.channel, ezb_get_short_address());
}

bool signalReceived(const ezb_app_signal_t *signal) {
  auto type = ezb_app_signal_get_type(signal);
  const void *params = ezb_app_signal_get_params(signal);
  logEvent("zigbee.signal", "name=%s id=0x%X attempt=%u state=%s", ezb_app_signal_to_string(type), (unsigned)type, attempt, phaseNames[phase]);
  if (type == EZB_ZDO_SIGNAL_SKIP_STARTUP) {
    ezb_err_t err = ezb_bdb_start_top_level_commissioning(EZB_BDB_MODE_INITIALIZATION);
    if (err != EZB_ERR_NONE) fail("bdb.init", err, true);
    return true;
  }
  if (type == EZB_BDB_SIGNAL_DEVICE_FIRST_START || type == EZB_BDB_SIGNAL_DEVICE_REBOOT || type == EZB_BDB_SIGNAL_STEERING) {
    auto bdb = static_cast<const ezb_bdb_signal_simple_params_t *>(params);
    unsigned status = bdb ? bdb->status : 0xFF;
    logEvent("bdb.result", "signal=%s status=0x%02X name=%s factory_new=%u attempt=%u elapsed_ms=%lu",
             ezb_app_signal_to_string(type), status, bdbName(status), ezb_bdb_is_factory_new(), attempt, (unsigned long)(millis() - startedAt));
    if (status == EZB_BDB_STATUS_IN_PROGRESS) return true;
    if (status != EZB_BDB_STATUS_SUCCESS) {
      fail(bdbName(status), status, type != EZB_BDB_SIGNAL_STEERING || !ezb_bdb_is_factory_new());
    } else if (type == EZB_BDB_SIGNAL_STEERING) {
      readNetwork();
      if (attempt && memcmp(target.ext.u8, actual.ext.u8, 8)) fail("network.mismatch", 0, true);
      else setPhase(JOINED);
    } else if (!ezb_bdb_is_factory_new()) {
      readNetwork();
      setPhase(RESTORED);
    } else {
      setPhase(BROWSE);
      scan(false);
    }
    return true;
  }
  if (type == EZB_ZDO_SIGNAL_PARENT_LOST || type == EZB_ZDO_SIGNAL_LEAVE) {
    if (type == EZB_ZDO_SIGNAL_LEAVE && params) {
      auto leave = static_cast<const ezb_zdo_signal_leave_params_t *>(params);
      logEvent("network.leave", "type=%u", leave->leave_type);
    }
    setPhase(LOST);
  }
  return false;
}

bool packetReceived(const ezb_apsde_data_ind_t *p) {
  if (!p) return false;
  logEvent("aps.rx", "attempt=%u src_mode=%u src_short=%04X ep=%u->%u profile=%04X cluster=%04X bytes=%u status=%02X lqi=%u",
           attempt, p->src_address.addr_mode, p->src_address.addr_mode == EZB_ADDR_MODE_SHORT ? p->src_address.u.short_addr : 0xFFFF,
           p->src_endpoint, p->dst_endpoint, p->profile_id, p->cluster_id, p->asdu_length, p->status, p->lqi);
  if (p->profile_id == 0x0104 && p->status == 0 && p->asdu && p->asdu_length >= 3) {
    const uint8_t *frame = p->asdu;
    bool manufacturerSpecific = (frame[0] & 4) != 0;
    unsigned seq = manufacturerSpecific ? 3 : 1;
    if (p->asdu_length >= seq + 2) {
      logEvent("zcl.rx", "cluster=%04X src_ep=%u dst_ep=%u type=%u direction=%u mfg_specific=%u tsn=%u command=%02X",
               p->cluster_id, p->src_endpoint, p->dst_endpoint, frame[0] & 3, (frame[0] >> 3) & 1,
               manufacturerSpecific, frame[seq], frame[seq+1]);
    }
  }
  return false; // przekazuje odebraną wiadomość do standardowej obsługi stosu
}

bool registerEndpoint() {
  ezb_zha_thermostat_config_t cfg = EZB_ZHA_THERMOSTAT_CONFIG();
  cfg.thermostat_cfg.local_temperature = INT16_MIN; // ZCL: pomiar niedostępny
  auto device = ezb_af_create_device_desc();
  auto ep = ezb_zha_create_thermostat(1, &cfg);
  auto basic = ep ? ezb_af_endpoint_get_cluster_desc(ep, EZB_ZCL_CLUSTER_ID_BASIC, EZB_ZCL_CLUSTER_SERVER) : nullptr;
  if (!basic || !device) return false;
  static const char maker[] = "\x03" "DIY", model[] = "\x0D" "ESP32-C5-Room";
  return ezb_zcl_basic_cluster_desc_add_attr(basic, EZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID, maker) == EZB_ERR_NONE
      && ezb_zcl_basic_cluster_desc_add_attr(basic, EZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID, model) == EZB_ERR_NONE
      && ezb_af_device_add_endpoint_desc(device, ep) == EZB_ERR_NONE
      && ezb_af_device_desc_register(device) == EZB_ERR_NONE;
}

void radioLoop(void *) {
  esp_err_t err = esp_zigbee_launch_mainloop();
  logEvent("radio.stopped", "result=%s", esp_err_to_name(err));
  if (esp_zigbee_lock_acquire(portMAX_DELAY)) {
    fail("radio.stopped", err, true);
    esp_zigbee_lock_release();
  }
  vTaskDelete(nullptr);
}

void startRadio() {
  esp_zigbee_config_t cfg{};
  cfg.device_config.device_type = EZB_NWK_DEVICE_TYPE_END_DEVICE;
  cfg.device_config.zed_config.ed_timeout = EZB_NWK_ED_TIMEOUT_64MIN;
  cfg.device_config.zed_config.keep_alive = 3000;
  cfg.platform_config.storage_partition_name = "nvs";
  cfg.platform_config.radio_config.radio_mode = ESP_ZIGBEE_RADIO_MODE_NATIVE;
  esp_err_t err = esp_zigbee_init(&cfg);
  if (err != ESP_OK) { fail("radio.init", err, true); return; }
  ezb_err_t zb = ezb_app_signal_add_handler(signalReceived);
  if (zb != EZB_ERR_NONE) { fail("signal.handler", zb, true); return; }
  ezb_aps_secur_enable_distributed_security(false);
  ezb_apsde_data_indication_handler_register(packetReceived);
  zb = ezb_bdb_set_primary_channel_set(allChannels);
  if (zb != EZB_ERR_NONE) { fail("radio.channels", zb, true); return; }
  if (!registerEndpoint()) { fail("endpoint.register", -1, true); return; }
  logEvent("endpoint.ready", "ep=1 profile=0104 device=0301 model=ESP32-C5-Room temperature=unknown");
  err = esp_zigbee_start(false);
  if (err != ESP_OK) { fail("radio.start", err, true); return; }
  ezb_set_rx_on_when_idle(true);
  if (xTaskCreate(radioLoop, "zigbee", 8192, nullptr, 5, nullptr) != pdPASS) { fail("radio.task", -1, true); return; }
  stackRunning = true;
}

void listNetworks() {
  if (phase == SCANNING) { logEvent("list.pending", "scan=%u", scanId); return; }
  logEvent("list", "scan=%u count=%u", scanId, count);
  for (unsigned i = 0; i < count; ++i) {
    char ext[17];
    extText(networks[i].ext, ext);
    logEvent("network", "index=%u ext=%s pan=%04X ch=%u permit=%u", i+1, ext, networks[i].pan, networks[i].channel, networks[i].open);
  }
}

void command(const char *line) {
  if (!strcmp(line, "log") || !strcmp(line, "d")) { replayLog(); return; }
  if (!strcmp(line, "help")) {
    logEvent("usb.help", "status | scan | list | pair <16 hex digits from ext> | discover AAAA[/EE] | log");
  } else if (!strcmp(line, "status")) {
    logEvent("usb.status", "fw=%s state=%s scan=%u networks=%u attempt=%u heap=%u last_error=%s",
             firmwareId, phaseNames[phase], scanId, count, attempt, ESP.getFreeHeap(), lastError[0] ? lastError : "none");
    if (phase == JOINED || phase == RESTORED) readNetwork();
  } else if (!strcmp(line, "scan")) {
    scan(true);
  } else if (!strcmp(line, "list")) {
    listNetworks();
  } else if (!strncmp(line, "discover ", 9)) {
    if (phase == JOINED || phase == RESTORED) discoverEndpoint(line+9);
    else logEvent("zdo.refused", "state=%s reason=join_first", phaseNames[phase]);
  } else if (!strncmp(line, "pair ", 5) && strlen(line+5) == 16) {
    if (phase != PICK && phase != BROWSE) { logEvent("pair.refused", "state=%s", phaseNames[phase]); return; }
    for (unsigned i = 0; i < count; ++i) {
      char ext[17];
      extText(networks[i].ext, ext);
      if (!strcasecmp(line+5, ext)) { selected = i; dirty = true; joinSelected("usb"); return; }
    }
    logEvent("pair.refused", "reason=ext_not_in_scan scan=%u", scanId);
  } else {
    logEvent("usb.error", "unknown command or invalid argument; type help");
  }
}

void readCommands() {
  static char line[52];
  static size_t used = 0;
  static bool tooLong = false;
  for (int i = 0; i < 128 && Serial.available(); ++i) {
    int ch = Serial.read();
    if (ch == '\r' || ch == '\n') {
      if (tooLong) logEvent("usb.error", "line too long");
      else if (used) { line[used] = 0; command(line); }
      tooLong = false;
      used = 0;
    } else if (used < sizeof(line)-1 && ch >= 32 && ch <= 126) {
      line[used++] = ch;
    } else {
      tooLong = true;
    }
  }
}

void handleButton(uint32_t now) {
  static bool raw = false, stable = false;
  static uint32_t changed = 0, pressed = 0;
  static Phase pressedIn = STARTING;
  static unsigned pressedScan = 0, pressedIndex = 0;
  bool down = digitalRead(bootPin) == LOW;
  if (raw != down) { raw = down; changed = now; }
  if (stable == raw || now - changed < 35) return;
  stable = raw;
  if (down) {
    pressed = now;
    pressedIn = phase;
    pressedScan = scanId;
    pressedIndex = selected;
    return;
  }
  unsigned long duration = now - pressed;
  logEvent("button", "held_ms=%lu state=%s", duration, phaseNames[phase]);
  if (phase != pressedIn || scanId != pressedScan || selected != pressedIndex) return;
  if (phase == PICK && duration >= 1500) joinSelected("boot");
  else if (phase == PICK && selected + 1 < count) { ++selected; dirty = true; }
  else if (phase == PICK || phase == BROWSE || phase == SCANNING || phase == FAILED) scan(true);
}

void tick() {
  uint32_t now = millis();
  handleButton(now);
  if (phase == BROWSE && digitalRead(bootPin) != LOW) {
    if (now - scannedAt >= max(scanInterval, count * pageInterval)) scan(false);
    else if (count > 1 && now - pageAt >= pageInterval) {
      selected = (selected + 1) % count;
      pageAt = now;
      dirty = true;
    }
  }
  if ((phase == SCANNING || phase == JOINING) && !overdue && now - startedAt >= 60000) {
    overdue = dirty = true;
    logEvent("radio.timeout", "state=%s elapsed_ms=%lu attempt=%u scan=%u",
             phaseNames[phase], (unsigned long)(now - startedAt), attempt, scanId);
    if (phase == JOINING) logEvent("pair.cancel", "result=0x%X", (unsigned)ezb_bdb_cancel_steering());
  }
}

void makeScreen(Screen &s) {
  snprintf(s.title, sizeof(s.title), "Termostat Zigbee");
  const char *line = "", *foot = "USB: help / status / log";
  const Network *net = nullptr;
  switch (phase) {
    case STARTING: line = "Uruchamianie radia"; break;
    case SCANNING: line = overdue ? "Brak wyniku skanu" : "Skanowanie kanalow 11-26"; break;
    case PICK:
    case BROWSE:
      snprintf(s.title, sizeof(s.title), "%s %u/%u", phase == PICK ? "Wybierz siec" : "Wykryte sieci", count ? selected + 1 : 0, count);
      if (count) net = &networks[selected];
      else line = "Brak sieci w zasiegu";
      foot = phase == PICK && count ? "BOOT: dalej/skan | przytrzymaj 1.5 s: paruj" : "BOOT: skanuj i wybierz siec";
      break;
    case JOINING: line = overdue ? "Brak odpowiedzi" : "Trwa dolaczanie..."; net = &target; break;
    case JOINED: line = "Dolaczono do sieci"; net = &actual; break;
    case RESTORED: line = "Zapisana siec Zigbee"; net = &actual; break;
    case FAILED: line = "Proba nieudana"; foot = "BOOT: nowy skan | USB: log"; break;
    case LOST: line = "Utracono siec Zigbee"; foot = "USB: log | RESET: wznow"; break;
    case FAULT: line = "Blad Zigbee"; break;
  }
  if (net) {
    char ext[17];
    extText(net->ext, ext);
    snprintf(s.detail, sizeof(s.detail), "PAN %04X  kanal %u  ext %s", net->pan, net->channel, ext);
    if (!*line) line = net->open ? "Parowanie otwarte" : "Parowanie zamkniete";
  } else if (phase == FAILED || phase == FAULT) {
    snprintf(s.detail, sizeof(s.detail), "%s", lastError);
  }
  snprintf(s.line, sizeof(s.line), "%s", line);
  snprintf(s.footer, sizeof(s.footer), "%s", foot);
}

void drawScreen(const Screen &s) {
  lcd.fillScreen(ST77XX_BLACK);
  lcd.setTextSize(2);
  lcd.setTextColor(ST77XX_CYAN);
  lcd.setCursor(8, 8); lcd.print(s.title);
  lcd.drawFastHLine(8, 32, 304, ST77XX_BLUE);
  lcd.setTextColor(ST77XX_WHITE);
  lcd.setCursor(8, 55); lcd.print(s.line);
  lcd.setTextSize(1);
  lcd.setCursor(8, 98); lcd.print(s.detail);
  lcd.setCursor(8, 151); lcd.print(s.footer);
}

void setup() {
  Serial.begin(115200);
  logEvent("boot", "fw=%s sketch=%s core=%s zigbee=%d.%d.%d reset=%d usb=115200",
           firmwareId, ESP.getSketchMD5().c_str(), ESP_ARDUINO_VERSION_STR,
           ESP_ZIGBEE_VER_MAJOR, ESP_ZIGBEE_VER_MINOR, ESP_ZIGBEE_VER_PATCH, esp_reset_reason());
  logEvent("usb.help", "status | scan | list | pair <ext> | discover AAAA[/EE] | log");
  pinMode(bootPin, INPUT_PULLUP);
  pinMode(backlight, OUTPUT); digitalWrite(backlight, LOW);
  pinMode(sdCs, OUTPUT); digitalWrite(sdCs, HIGH);
  SPI.begin(lcdClock, sdMiso, lcdMosi, lcdCs);
  lcd.init(172, 320); lcd.setRotation(1); lcd.setTextWrap(false);
  Screen initial{};
  makeScreen(initial); drawScreen(initial);
  digitalWrite(backlight, HIGH);
  startRadio();
}

void loop() {
  Screen screen{};
  bool redraw = false;
  if (!stackRunning || esp_zigbee_lock_acquire(pdMS_TO_TICKS(20))) {
    readCommands();
    tick();
    redraw = dirty;
    if (redraw) { makeScreen(screen); dirty = false; }
    if (stackRunning) esp_zigbee_lock_release();
  }
  if (redraw) drawScreen(screen);
  serviceLog();
  delay(10);
}
