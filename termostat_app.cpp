#include <Arduino.h>
#include <SPI.h>
#include <Adafruit_ST7789.h>
#include <esp_zigbee.h>
#include <ezbee/zha.h>
#include <ezbee/zdo/zdo_nwk_mgmt.h>
#include <ezbee/zdo/zdo_bind_mgmt.h>
#include <ezbee/zdo/zdo_dev_srv_disc.h>
#include <ezbee/zcl/zcl_general_cmd.h>
#include <ezbee/zcl/cluster/basic_desc.h>
#include <ezbee/zcl/cluster/identify.h>
#include <ezbee/zcl/cluster/identify_desc.h>
#include <ezbee/zcl/cluster/thermostat_desc.h>
#include "odczyt.h"
#include "diagnostyka.h"

#if !defined(CONFIG_IDF_TARGET_ESP32C5) || !defined(ZIGBEE_MODE_ED)
#error "Wybierz ESP32C5 Dev Module i Zigbee ED (end device)."
#endif

namespace {
constexpr uint8_t thermostatEp = 1, sensorEp = 2, pumpEp = 1;
constexpr uint16_t basic = 0, identify = 3, thermostat = 0x0201, temperature = 0x0402;
constexpr uint32_t channels = 0x07fff800, reportInterval = 30000;
constexpr int16_t invalidTemperature = INT16_MIN;
constexpr uint16_t bindingClusters[] = {basic, thermostat, temperature};
constexpr uint8_t bindingEndpoints[] = {thermostatEp, thermostatEp, sensorEp};
constexpr char maker[] = "\x03" "DIY", model[] = "\x0D" "ESP32-C5-Room";

enum class Stage {
  Boot, Idle, Scanning, Select, Joining, Reconnect, ReadModel, ModelReply, ReadAddress,
  AddressReply, Table, TableReply, Identify, IdentifyReply, Query, QueryReply,
  Bind, BindReply, Linked, Unsupported, Fault
};

Stage stage = Stage::Boot;
uint32_t due = 0, identifyUntil = 0, nextReport = 0, nextSet = 0, nextVerify = 0;
uintptr_t generation = 0;
bool started = false, foreign = false, initialQuery = false, verified = false;
bool setConfirmed = false, reportSent = false;
bool joinStatus = false;
uint8_t page = 0, tableTotal = 0, bindings = 0, bindingIndex = 0;
uint8_t sequence = 0, networkChannel = 0;
int16_t desired = 1600, reported = invalidTemperature;
uint32_t lastReport = 0;
ezb_extpanid_t candidate{}, selected{};
ezb_extaddr_t coordinator{};
RoomSensor room;
Adafruit_ST7789 lcd(&SPI, 23, 24, 26);

bool reached(uint32_t time) { return int32_t(millis() - time) >= 0; }
void move(Stage next, uint32_t delayMs = 0) {
  stage = next;
  due = millis() + delayMs;
}
void restartChecks(const char *reason) {
  logEvent("zigbee.retry", "reason=%s", reason);
  ++generation;
  initialQuery = verified = setConfirmed = reportSent = false;
  identifyUntil = 0;
  reported = invalidTemperature;
  move(Stage::ReadModel, 5000);
}
bool validAddress(uint64_t a) { return a && a != UINT64_MAX; }
bool connected() { return ezb_bdb_dev_joined(); }

bool pumpHeader(const ezb_zcl_cmd_hdr_t *h, uint16_t cluster, uint8_t target = thermostatEp) {
  return h && h->src_addr.addr_mode == EZB_ADDR_MODE_SHORT && h->src_addr.u.short_addr == 0 &&
         h->src_ep == pumpEp && h->dst_ep == target && h->cluster_id == cluster && h->profile_id == 0x0104;
}
bool stringAttr(const ezb_zcl_read_attr_rsp_variable_t *v, const char *expected) {
  if (v->status || v->attr_type != 0x42 || !v->attr_value) return false;
  auto raw = static_cast<const uint8_t *>(v->attr_value);
  size_t n = strlen(expected);
  if (raw[0] < n || raw[0] == 255 || memcmp(raw + 1, expected, n)) return false;
  for (size_t i = n + 1; i <= raw[0]; ++i) if (raw[i] != ' ' && raw[i] != 0) return false;
  return true;
}
bool readAttrs(uint16_t cluster, uint16_t *attrs, uint8_t count) {
  ezb_zcl_read_attr_cmd_t req{};
  ezb_address_set_short(&req.cmd_ctrl.dst_addr, 0);
  req.cmd_ctrl.src_ep = thermostatEp;
  req.cmd_ctrl.dst_ep = pumpEp;
  req.cmd_ctrl.cluster_id = cluster;
  req.payload.attr_number = count;
  req.payload.attr_field = attrs;
  return ezb_zcl_read_attr_cmd_req(&req) == EZB_ERR_NONE;
}
bool query(uint8_t source) {
  ezb_zcl_identify_query_cmd_t req{};
  ezb_address_set_short(&req.cmd_ctrl.dst_addr, 0);
  req.cmd_ctrl.src_ep = source;
  req.cmd_ctrl.dst_ep = pumpEp;
  req.cmd_ctrl.dis_default_rsp = true;
  return ezb_zcl_identify_identify_query_cmd_req(&req) == EZB_ERR_NONE;
}

void newTable() {
  page = tableTotal = bindings = 0;
  foreign = false;
  move(Stage::Table);
}
void readyToReport() {
  nextSet = nextReport = nextVerify = millis();
  move(Stage::Linked);
  logEvent("atlantic.bindings", "confirmed=3; oczekuje na potwierdzenie pomiaru");
}

void zclCallback(ezb_zcl_core_action_callback_id_t kind, void *data) {
  if (!data) return;
  if (kind == EZB_ZCL_CORE_IDENTIFY_QUERY_RSP_CB_ID && stage == Stage::QueryReply) {
    const auto &r = *static_cast<const ezb_zcl_identify_query_rsp_message_t *>(data);
    if (!pumpHeader(r.in.header, identify) || r.in.timeout < 10 || r.in.timeout == UINT16_MAX) return;
    initialQuery = true;
    identifyUntil = millis() + 1000UL * r.in.timeout;
    move(Stage::Bind);
    return;
  }
  if (kind != EZB_ZCL_CORE_READ_ATTR_RSP_CB_ID) return;
  const auto &r = *static_cast<const ezb_zcl_cmd_read_attr_rsp_message_t *>(data);
  if (stage == Stage::ModelReply && pumpHeader(r.in.header, basic)) {
    bool isMaker = false, isModel = false;
    for (auto v = r.in.variables; v; v = v->next) {
      if (v->attr_id == 4) isMaker = stringAttr(v, "ATLANTIC GROUP");
      if (v->attr_id == 5) isModel = stringAttr(v, "CESA V2");
    }
    if (isMaker && isModel) {
      logEvent("atlantic.model", "ATLANTIC GROUP CESA V2");
      move(Stage::ReadAddress);
    } else {
      logEvent("atlantic.refused", "reason=unsupported_model");
      move(Stage::Unsupported);
    }
  } else if (stage == Stage::IdentifyReply && pumpHeader(r.in.header, identify)) {
    uint16_t seconds = 0;
    for (auto v = r.in.variables; v; v = v->next)
      if (!v->status && v->attr_id == 0 && v->attr_type == 0x21 && v->attr_value)
        memcpy(&seconds, v->attr_value, sizeof(seconds));
    if (seconds >= 12 && seconds != UINT16_MAX) {
      identifyUntil = millis() + 1000UL * seconds;
      move(Stage::Query);
    } else {
      move(Stage::Identify, 2500);
    }
  } else if (stage == Stage::Linked && pumpHeader(r.in.header, thermostat)) {
    for (auto v = r.in.variables; v; v = v->next) {
      if (v->status || v->attr_type != 0x29 || !v->attr_value) continue;
      int16_t value;
      memcpy(&value, v->attr_value, sizeof(value));
      if (v->attr_id == 0x0012 && value == desired && !setConfirmed) {
        setConfirmed = true;
        logEvent("atlantic.setpoint", "confirmed_centi=%d", value);
      }
      if (v->attr_id == 0 && reportSent && value == reported && !verified) {
        verified = true;
        logEvent("atlantic.active", "temperature_centi=%d", value);
      }
    }
  }
}

void addressReply(const ezb_zdo_ieee_addr_req_result_t *result, void *ctx) {
  if (stage != Stage::AddressReply || uintptr_t(ctx) != generation) return;
  auto r = result ? result->rsp : nullptr;
  ezb_extaddr_t local{};
  ezb_get_extended_address(&local);
  if (!result || result->error || !r || r->status || r->nwk_addr_remote_dev ||
      !validAddress(r->ieee_addr_remote_dev.u64) || local.u64 == r->ieee_addr_remote_dev.u64) {
    restartChecks("coordinator_address");
    return;
  }
  coordinator = r->ieee_addr_remote_dev;
  newTable();
}

void tableReply(const ezb_zdo_nwk_mgmt_bind_req_result_t *result, void *ctx) {
  if (stage != Stage::TableReply || uintptr_t(ctx) != generation) return;
  auto r = result ? result->rsp : nullptr;
  if (!result || result->error || !r || r->status || r->start_index != page ||
      (page && r->binding_table_entries != tableTotal) ||
      (r->binding_table_list_count && !r->binding_table_list)) {
    restartChecks("binding_table");
    return;
  }
  tableTotal = r->binding_table_entries;
  unsigned end = unsigned(page) + r->binding_table_list_count;
  if (end > tableTotal || (end < tableTotal && end == page)) {
    restartChecks("binding_page");
    return;
  }
  ezb_extaddr_t local{};
  ezb_get_extended_address(&local);
  for (unsigned i = 0; i < r->binding_table_list_count; ++i) {
    const auto &item = r->binding_table_list[i];
    if (item.src_ep != pumpEp) continue;
    for (uint8_t n = 0; n < 3; ++n) {
      if (item.cluster_id != bindingClusters[n]) continue;
      if (item.dst_addr_mode == EZB_ADDR_MODE_EXT && item.dst_ep == bindingEndpoints[n] &&
          ezb_eui64_compare(&local, &item.dst_addr.extended_addr) &&
          ezb_eui64_compare(&coordinator, &item.src_addr)) bindings |= 1u << n;
      else foreign = true;
    }
  }
  if (end < tableTotal) {
    page = end;
    move(Stage::Table);
  } else if (foreign) {
    logEvent("atlantic.refused", "reason=existing_binding_on_EP1");
    move(Stage::Unsupported);
  } else if (bindings == 7) {
    readyToReport();
  } else {
    bindingIndex = 0;
    while (bindings & (1u << bindingIndex)) ++bindingIndex;
    move(initialQuery && int32_t(identifyUntil - millis()) >= 10000 ? Stage::Bind : Stage::Identify);
  }
}

void bindingReply(const ezb_zdp_bind_req_result_t *result, void *ctx) {
  if (stage != Stage::BindReply || uintptr_t(ctx) != generation) return;
  auto r = result ? result->rsp : nullptr;
  if (!result || result->error || !r || r->status) {
    restartChecks("bind_response");
    return;
  }
  logEvent("atlantic.bind", "cluster=%04X status=00", bindingClusters[bindingIndex]);
  newTable();
}

void scanReply(ezb_nwk_active_scan_result_t *r, void *) {
  if (stage != Stage::Scanning) return;
  if (!r) {
    move(!foreign && validAddress(candidate.u64) ? Stage::Select : Stage::Idle, foreign ? 6000 : 0);
    if (foreign) logEvent("zigbee.scan", "wiecej_niz_jeden_otwarty_koordynator");
    if (stage == Stage::Idle && !foreign) due = millis() + 4000;
    return;
  }
  if (!r->permit_join || !r->enddev_capacity || r->shortaddr != 0 || !validAddress(r->extpanid.u64)) return;
  logEvent("zigbee.open", "kanal=%u rssi=%d", r->channel_number, r->rssi);
  if (!candidate.u64) candidate = r->extpanid;
  else if (!ezb_eui64_compare(&candidate, &r->extpanid)) foreign = true;
}
void beginScan() {
  candidate = {};
  foreign = false;
  ezb_nwk_scan_req_t req{};
  req.scan_type = EZB_NWK_SCAN_TYPE_ACTIVE;
  req.scan_channels = channels;
  req.scan_duration = 4;
  req.active_scan_cb = scanReply;
  move(Stage::Scanning, 15000);
  if (ezb_nwk_scan(&req) != EZB_ERR_NONE) move(Stage::Idle, 5000);
}
bool signalCallback(const ezb_app_signal_t *sig) {
  auto type = ezb_app_signal_get_type(sig);
  if (type == EZB_ZDO_SIGNAL_SKIP_STARTUP) {
    if (ezb_bdb_start_top_level_commissioning(EZB_BDB_MODE_INITIALIZATION) != EZB_ERR_NONE)
      move(Stage::Fault);
    return true;
  }
  if (type == EZB_ZDO_SIGNAL_PARENT_LOST || type == EZB_ZDO_SIGNAL_LEAVE) {
    joinStatus = verified = false;
    ++generation;
    move(ezb_bdb_is_factory_new() ? Stage::Idle : Stage::Reconnect, 5000);
    logEvent("zigbee.lost", "ponawiam_polaczenie");
    return false;
  }
  if (type != EZB_BDB_SIGNAL_DEVICE_FIRST_START && type != EZB_BDB_SIGNAL_DEVICE_REBOOT &&
      type != EZB_BDB_SIGNAL_STEERING) return false;
  auto p = static_cast<const ezb_bdb_signal_simple_params_t *>(ezb_app_signal_get_params(sig));
  unsigned result = p ? p->status : 0xff;
  if (result == EZB_BDB_STATUS_IN_PROGRESS) return true;
  logEvent("zigbee.bdb", "signal=%s status=%02X", ezb_app_signal_to_string(type), result);
  if (result != EZB_BDB_STATUS_SUCCESS) {
    joinStatus = verified = false;
    move(ezb_bdb_is_factory_new() ? Stage::Idle : Stage::Reconnect, 7000);
    return true;
  }
  if (ezb_bdb_is_factory_new()) {
    move(Stage::Idle);
    return true;
  }
  ezb_extpanid_t current{};
  ezb_get_extended_panid(&current);
  if (type == EZB_BDB_SIGNAL_STEERING && !ezb_eui64_compare(&current, &selected)) {
    move(Stage::Unsupported);
    return true;
  }
  selected = current;
  networkChannel = ezb_get_current_channel();
  joinStatus = true;
  initialQuery = verified = false;
  identifyUntil = 0;
  move(Stage::ReadModel, 700);
  return true;
}

bool transmit(uint16_t cluster, int16_t value) {
  bool report = cluster == temperature;
  uint8_t data[] = {uint8_t(report ? 8 : 0), ++sequence, uint8_t(report ? 0x0a : 2),
                    uint8_t(report ? 0 : 0x12), 0, 0x29, uint8_t(value), uint8_t(uint16_t(value) >> 8)};
  ezb_apsde_data_req_t req{};
  ezb_address_set_short(&req.dst_address, 0);
  req.src_endpoint = report ? sensorEp : thermostatEp;
  req.dst_endpoint = pumpEp;
  req.profile_id = 0x0104;
  req.cluster_id = cluster;
  req.tx_options = EZB_APSDE_TX_OPT_ACK_TX;
  req.asdu_length = sizeof(data);
  req.asdu = data;
  auto err = ezb_apsde_data_request(&req);
  logEvent("atlantic.tx", "cluster=%04X centi=%d tsn=%u err=%d", cluster, value, sequence, int(err));
  return err == EZB_ERR_NONE;
}
void transmitConfirm(const ezb_apsde_data_confirm_t *p) {
  if (!p || p->profile_id != 0x0104 || p->dst_endpoint != pumpEp || p->asdu_length != 8 ||
      !p->asdu || (p->cluster_id != thermostat && p->cluster_id != temperature)) return;
  logEvent("atlantic.aps", "cluster=%04X tsn=%u status=%02X", p->cluster_id, p->asdu[1], p->status);
}

void radioTick() {
  if (joinStatus && !connected()) {
    joinStatus = verified = false;
    ++generation;
    move(Stage::Reconnect, 5000);
  }
  if (!reached(due)) return;
  switch (stage) {
    case Stage::Idle: beginScan(); break;
    case Stage::Scanning:
      logEvent("zigbee.error", "scan_timeout");
      move(Stage::Fault); break;
    case Stage::Select:
      selected = candidate;
      ezb_set_use_extended_panid(&selected);
      move(Stage::Joining, 60000);
      if (ezb_bdb_start_top_level_commissioning(EZB_BDB_MODE_NETWORK_STEERING) != EZB_ERR_NONE)
        move(Stage::Idle, 5000);
      break;
    case Stage::Joining:
      ezb_bdb_cancel_steering();
      move(Stage::Idle, 5000); break;
    case Stage::Reconnect:
      due = millis() + 25000;
      ezb_bdb_start_top_level_commissioning(EZB_BDB_MODE_INITIALIZATION); break;
    case Stage::ReadModel: {
      static uint16_t ids[] = {4, 5};
      move(Stage::ModelReply, 7000);
      if (!readAttrs(basic, ids, 2)) restartChecks("basic_request");
      break;
    }
    case Stage::ReadAddress: {
      ezb_zdo_ieee_addr_req_t req{};
      req.field.request_type = ZDO_ADDR_REQUEST_TYPE_SINGLE_DEVICE;
      req.cb = addressReply;
      req.user_ctx = reinterpret_cast<void *>(++generation);
      move(Stage::AddressReply, 7000);
      if (ezb_zdo_ieee_addr_req(&req) != EZB_ERR_NONE) restartChecks("ieee_request");
      break;
    }
    case Stage::Table: {
      ezb_zdo_nwk_mgmt_bind_req_t req{};
      req.field.start_index = page;
      req.cb = tableReply;
      req.user_ctx = reinterpret_cast<void *>(++generation);
      move(Stage::TableReply, 7000);
      if (ezb_zdo_nwk_mgmt_bind_req(&req) != EZB_ERR_NONE) restartChecks("table_request");
      break;
    }
    case Stage::Identify: {
      static uint16_t id = 0;
      move(Stage::IdentifyReply, 7000);
      if (!readAttrs(identify, &id, 1)) restartChecks("identify_request");
      break;
    }
    case Stage::Query:
      query(sensorEp);
      move(Stage::QueryReply, 7000);
      if (!query(thermostatEp)) restartChecks("identify_query");
      break;
    case Stage::Bind: {
      if (!initialQuery || int32_t(identifyUntil - millis()) < 10000) {
        move(Stage::Identify);
        break;
      }
      ezb_zdo_bind_req_t req{};
      req.field.src_addr = coordinator;
      req.field.src_ep = pumpEp;
      req.field.cluster_id = bindingClusters[bindingIndex];
      req.field.dst_addr_mode = EZB_ADDR_MODE_EXT;
      ezb_get_extended_address(&req.field.dst_addr.extended_addr);
      req.field.dst_ep = bindingEndpoints[bindingIndex];
      req.cb = bindingReply;
      req.user_ctx = reinterpret_cast<void *>(++generation);
      move(Stage::BindReply, 7000);
      if (ezb_zdo_bind_req(&req) != EZB_ERR_NONE) restartChecks("bind_request");
      break;
    }
    case Stage::Linked: {
      if (!room.valid || millis() - room.measuredAt > 15000) break;
      if (!setConfirmed && reached(nextSet)) {
        nextSet = millis() + 15000;
        transmit(thermostat, desired);
      }
      if (reached(nextReport)) {
        nextReport = millis() + reportInterval;
        if (transmit(temperature, room.value)) {
          reported = room.value;
          reportSent = true;
          lastReport = millis();
        }
      }
      if ((!verified || !setConfirmed) && reached(nextVerify)) {
        static uint16_t ids[] = {0, 0x0012};
        nextVerify = millis() + 2500;
        readAttrs(thermostat, ids, 2);
      }
      break;
    }
    case Stage::ModelReply: case Stage::AddressReply: case Stage::TableReply:
    case Stage::IdentifyReply: case Stage::QueryReply: case Stage::BindReply:
      restartChecks("response_timeout"); break;
    default: break;
  }
}

constexpr int16_t minSetpoint = 500, maxSetpoint = 3200;

void updateTarget(int16_t centi, const char *source) {
  desired = centi;
  setConfirmed = false;
  nextSet = nextVerify = millis();
  logEvent("set", "target_centi=%d source=%s", desired, source);
}

bool setTemperature(const char *p) {
  unsigned whole = 0, digits = 0;
  while (*p >= '0' && *p <= '9' && digits < 2) {
    whole = whole * 10 + unsigned(*p++ - '0'); ++digits;
  }
  if (!digits) return false;
  unsigned part = 0;
  if (*p == '.' || *p == ',') {
    ++p;
    if (*p < '0' || *p > '9') return false;
    part = 10 * unsigned(*p++ - '0');
    if (*p >= '0' && *p <= '9') part += unsigned(*p++ - '0');
  }
  unsigned centi = whole * 100 + part;
  if (*p || centi < minSetpoint || centi > maxSetpoint) return false;
  updateTarget(centi, "usb");
  return true;
}
const char *stateLabel() {
  if (stage == Stage::Linked) return verified ? "POLACZONY" : "SPRAWDZAM POMIAR";
  if (stage == Stage::Unsupported) return "SPRAWDZ POMPE";
  if (stage == Stage::Fault) return "BLAD RADIA";
  if (stage == Stage::Reconnect) return "WRACAM DO SIECI";
  if (stage == Stage::Idle || stage == Stage::Scanning || stage == Stage::Select) return "SZUKAM SIECI";
  if (stage == Stage::Boot || stage == Stage::Joining) return "LACZENIE ZIGBEE";
  if (stage == Stage::Identify || stage == Stage::IdentifyReply) return "DODAJ TERMOSTAT";
  return "REJESTRACJA";
}
constexpr uint8_t bootPin = 28;
class BootClicks {
 public:
  int update(bool down, uint32_t now) {
    if (down != raw) {
      raw = down;
      changedAt = now;
    }
    if (raw != stable && now - changedAt >= 35) {
      stable = raw;
      if (stable) {
        pressedAt = changedAt;
        if (pending && pressedAt - releasedAt >= doubleWindow) {
          pending = false;
          return 1;
        }
      } else if (changedAt - pressedAt <= 600) {
        if (pending) {
          pending = false;
          return -1;
        }
        pending = true;
        releasedAt = changedAt;
      } else if (pending) {
        pending = false;
        return 1;
      }
    }
    if (pending && !raw && !stable && now - releasedAt >= doubleWindow) {
      pending = false;
      return 1;
    }
    return 0;
  }
 private:
  static constexpr uint32_t doubleWindow = 350;
  bool raw = false, stable = false, pending = false;
  uint32_t changedAt = 0, pressedAt = 0, releasedAt = 0;
};

void readBootButton() {
  static BootClicks button;
  int action = button.update(digitalRead(bootPin) == LOW, millis());
  if (!action) return;
  int16_t next = constrain(desired + action * 100, int(minSetpoint), int(maxSetpoint));
  if (next != desired) updateTarget(next, "boot");
  else logEvent("set.limit", "target_centi=%d source=boot", desired);
}

constexpr char usbCommands[] = "set=16 | status | help | log";

bool commandSpace(char c) { return c == ' ' || c == '\t'; }

void handleSerialLine(char *line, size_t length, bool overflow) {
  if (overflow) {
    logEvent("serial.error", "linia zbyt dluga lub niedozwolony znak; %s", usbCommands);
    return;
  }
  while (length && commandSpace(line[length - 1])) --length;
  line[length] = 0;
  while (commandSpace(*line)) ++line;
  if (!*line) return;
  for (char *p = line; *p; ++p)
    if (*p >= 'A' && *p <= 'Z') *p = char(*p - 'A' + 'a');

  if (!strcmp(line, "status"))
    logEvent("status", "stan=%s temp_centi=%d cel_centi=%d kanal=%u bind=%u potw_nastawe=%u",
             stateLabel(), room.valid ? room.value : invalidTemperature, desired, networkChannel, bindings, setConfirmed);
  else if (!strcmp(line, "help")) logEvent("help", "%s; zakres nastawy 5..32 C", usbCommands);
  else if (!strcmp(line, "log")) replayLog();
  else if (strncmp(line, "set=", 4) || !setTemperature(line + 4))
    logEvent("serial.error", "nieznana komenda albo niepoprawna nastawa; %s", usbCommands);
}

void serialInput() {
  static char line[40];
  static size_t length = 0;
  static bool overflow = false;
  for (unsigned i = 0; i < 100 && Serial.available(); ++i) {
    int c = Serial.read();
    if (c == '\n' || c == '\r') {
      handleSerialLine(line, length, overflow);
      length = 0;
      overflow = false;
    } else if ((c == '\t' || (c >= 32 && c <= 126)) && length < sizeof(line) - 1) {
      line[length++] = char(c);
    } else {
      overflow = true;
    }
  }
}


bool addIdentity(ezb_af_ep_desc_t ep) {
  auto cluster = ezb_af_endpoint_get_cluster_desc(ep, basic, EZB_ZCL_CLUSTER_SERVER);
  return cluster &&
         ezb_zcl_basic_cluster_desc_add_attr(cluster, EZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID, maker) == EZB_ERR_NONE &&
         ezb_zcl_basic_cluster_desc_add_attr(cluster, EZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID, model) == EZB_ERR_NONE;
}
bool addEndpoints() {
  ezb_zha_thermostat_config_t cfg = EZB_ZHA_THERMOSTAT_CONFIG();
  cfg.thermostat_cfg.local_temperature = invalidTemperature;
  cfg.thermostat_cfg.control_sequence_of_operation = EZB_ZCL_THERMOSTAT_CONTROL_SEQUENCE_OF_OPERATION_HEATING_ONLY;
  cfg.thermostat_cfg.system_mode = EZB_ZCL_THERMOSTAT_SYSTEM_MODE_OFF;
  ezb_zha_temperature_sensor_config_t sensor = EZB_ZHA_TEMPERATURE_SENSOR_CONFIG();
  sensor.temp_meas_cfg.measured_value = invalidTemperature;
  sensor.temp_meas_cfg.min_measured_value = -4000;
  sensor.temp_meas_cfg.max_measured_value = 8500;
  auto device = ezb_af_create_device_desc();
  auto roomEp = ezb_zha_create_thermostat(thermostatEp, &cfg);
  auto measureEp = ezb_zha_create_temperature_sensor(sensorEp, &sensor);
  if (!device || !roomEp || !measureEp || !addIdentity(roomEp) || !addIdentity(measureEp)) return false;
  if (!ezb_af_endpoint_get_cluster_desc(roomEp, identify, EZB_ZCL_CLUSTER_CLIENT) &&
      ezb_af_endpoint_add_cluster_desc(roomEp, ezb_zcl_identify_create_cluster_desc(nullptr, EZB_ZCL_CLUSTER_CLIENT)) != EZB_ERR_NONE) return false;
  if (!ezb_af_endpoint_get_cluster_desc(roomEp, basic, EZB_ZCL_CLUSTER_CLIENT) &&
      ezb_af_endpoint_add_cluster_desc(roomEp, ezb_zcl_basic_create_cluster_desc(nullptr, EZB_ZCL_CLUSTER_CLIENT)) != EZB_ERR_NONE) return false;
  if (!ezb_af_endpoint_get_cluster_desc(roomEp, thermostat, EZB_ZCL_CLUSTER_CLIENT) &&
      ezb_af_endpoint_add_cluster_desc(roomEp, ezb_zcl_thermostat_create_cluster_desc(nullptr, EZB_ZCL_CLUSTER_CLIENT)) != EZB_ERR_NONE) return false;
  return ezb_af_device_add_endpoint_desc(device, roomEp) == EZB_ERR_NONE &&
         ezb_af_device_add_endpoint_desc(device, measureEp) == EZB_ERR_NONE &&
         ezb_af_device_desc_register(device) == EZB_ERR_NONE;
}
void zigbeeTask(void *) {
  esp_zigbee_launch_mainloop();
  if (esp_zigbee_lock_acquire(portMAX_DELAY)) {
    move(Stage::Fault);
    esp_zigbee_lock_release();
  }
  vTaskDelete(nullptr);
}
bool initRadio() {
  esp_zigbee_config_t cfg{};
  cfg.device_config.device_type = EZB_NWK_DEVICE_TYPE_END_DEVICE;
  cfg.device_config.zed_config.ed_timeout = EZB_NWK_ED_TIMEOUT_64MIN;
  cfg.device_config.zed_config.keep_alive = 3000;
  cfg.platform_config.storage_partition_name = "nvs";
  cfg.platform_config.radio_config.radio_mode = ESP_ZIGBEE_RADIO_MODE_NATIVE;
  if (esp_zigbee_init(&cfg) != ESP_OK || ezb_app_signal_add_handler(signalCallback) != EZB_ERR_NONE ||
      ezb_bdb_set_primary_channel_set(channels) != EZB_ERR_NONE || !addEndpoints()) return false;
  ezb_aps_secur_enable_distributed_security(false);
  ezb_apsde_data_confirm_handler_register(transmitConfirm);
  ezb_zcl_core_action_handler_register(zclCallback);
  if (esp_zigbee_start(false) != ESP_OK) return false;
  ezb_set_rx_on_when_idle(true);
  return xTaskCreate(zigbeeTask, "zigbee", 8192, nullptr, 5, nullptr) == pdPASS;
}

struct Display {
  const char *state;
  int16_t current, target;
  uint8_t channel, mask;
  bool active, sent, confirmed;
  uint32_t age;
};
Display snapshot() {
  return {stateLabel(), room.valid ? room.value : invalidTemperature, desired, networkChannel,
          bindings, verified, reportSent, setConfirmed, reportSent ? (millis() - lastReport)/1000 : 0};
}
void draw(const Display &s) {
  constexpr uint16_t bg = 0x08a4, card = 0x1928, muted = 0x9d37, cyan = 0x4eff, amber = 0xff00;
  char buf[64];
  static bool first = true;
  static Display last{};
  if (first) {
    lcd.fillScreen(bg);
    lcd.setTextSize(1);
    lcd.setTextColor(ST77XX_WHITE);
    lcd.setCursor(12, 12); lcd.print("TERMOSTAT / ATLANTIC");
    lcd.drawFastHLine(12, 28, 296, muted);
    lcd.fillRoundRect(12, 39, 144, 82, 8, card);
    lcd.fillRoundRect(164, 39, 144, 82, 8, card);
    lcd.setTextColor(muted);
    lcd.setCursor(23, 50); lcd.print("TEMPERATURA");
    lcd.setCursor(175, 50); lcd.print("NASTAWA");
    lcd.setCursor(128, 99); lcd.print("C");
    lcd.setCursor(280, 99); lcd.print("C");
  }
  if (first || s.state != last.state) {
    lcd.setTextSize(1);
    lcd.fillRect(174, 9, 134, 13, bg);
    lcd.setTextColor(s.active ? cyan : amber);
    lcd.setCursor(175, 12); lcd.print(s.state);
  }
  if (first || s.current != last.current) {
    lcd.fillRect(23, 72, 124, 25, card);
    lcd.setTextSize(3);
    lcd.setTextColor(cyan);
    lcd.setCursor(23, 73);
    if (s.current == invalidTemperature) lcd.print("--.-");
    else { snprintf(buf, sizeof(buf), "%.1f", s.current / 100.0); lcd.print(buf); }
  }
  if (first || s.target != last.target) {
    lcd.fillRect(175, 72, 124, 25, card);
    lcd.setTextSize(3);
    lcd.setTextColor(amber);
    lcd.setCursor(175, 73);
    snprintf(buf, sizeof(buf), "%.1f", s.target / 100.0);
    lcd.print(buf);
  }
  lcd.setTextSize(1);
  lcd.setTextColor(muted, bg);
  if (first || s.channel != last.channel || s.mask != last.mask || s.confirmed != last.confirmed ||
      s.sent != last.sent || s.age != last.age) {
    lcd.fillRect(12, 133, 296, 10, bg);
    lcd.setCursor(12, 134);
    snprintf(buf, sizeof(buf), "CH %u   BIND %u/3   %s", s.channel, unsigned(__builtin_popcount(s.mask)),
             s.confirmed ? "NASTAWA OK" : "NASTAWA OCZEKUJE");
    lcd.print(buf);
    if (s.sent) {
      snprintf(buf, sizeof(buf), "   R:%lus", (unsigned long)s.age);
      lcd.print(buf);
    }
  }
  bool sensorChanged = (s.current == invalidTemperature) != (last.current == invalidTemperature);
  if (first || sensorChanged) {
    lcd.fillRect(12, 150, 296, 10, bg);
    lcd.setCursor(12, 151);
    if (s.current == invalidTemperature)
      snprintf(buf, sizeof(buf), "AHT20 BRAK POMIARU   BOOT: 1x +1C / 2x -1C");
    else snprintf(buf, sizeof(buf), "BOOT: 1x +1C / 2x -1C   USB 115200");
    lcd.print(buf);
  }
  last = s;
  first = false;
}
} // namespace

void startThermostat() {
  Serial.setTxBufferSize(2048);
  Serial.begin(115200);
  Serial.setTxTimeoutMs(10);
  room.begin();
  pinMode(bootPin, INPUT_PULLUP);
  pinMode(10, OUTPUT);
  pinMode(4, OUTPUT);
  digitalWrite(4, HIGH);
  SPI.begin(7, 5, 6, 23);
  lcd.init(172, 320);
  lcd.setRotation(1);
  lcd.setTextWrap(false);
  digitalWrite(10, HIGH);
  logEvent("boot", "autonomiczny_termostat AHT20 SDA=2 SCL=3 domyslna_nastawa=16.00C");
  logEvent("help", "USB 115200: %s", usbCommands);
  started = initRadio();
  if (!started) move(Stage::Fault);
}

void runThermostat() {
  static uint32_t screenAt = 0, sensorLogAt = 0;
  static bool sensorWasValid = false;
  if (Serial.available()) noteUsbInput();
  if (room.poll() && (room.valid != sensorWasValid || reached(sensorLogAt))) {
    sensorLogAt = millis() + 30000;
    sensorWasValid = room.valid;
    if (room.valid) logEvent("aht20", "temperature_centi=%d", room.value);
    else logEvent("aht20.error", "brak_poprawnego_pomiaru");
  }
  bool redraw = false;
  Display display{};
  if (!started || esp_zigbee_lock_acquire(pdMS_TO_TICKS(20))) {
    serialInput();
    readBootButton();
    if (started) radioTick();
    if (reached(screenAt)) {
      screenAt = millis() + 1000;
      display = snapshot();
      redraw = true;
    }
    if (started) esp_zigbee_lock_release();
  }
  if (redraw) draw(display);
  serviceLog();
  delay(10);
}
