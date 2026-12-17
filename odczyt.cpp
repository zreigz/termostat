#include <Arduino.h>
#include <esp_zigbee.h>
#include "diagnostyka.h"
#include "odczyt.h"

namespace {
bool readHex(const char *text, unsigned digits, unsigned &number) {
  number = 0;
  for (unsigned i = 0; i < digits; ++i) {
    char c = text[i];
    if (c >= '0' && c <= '9') number = 16 * number + (c - '0');
    else if (c >= 'a' && c <= 'f') number = 16 * number + (c - 'a') + 10;
    else if (c >= 'A' && c <= 'F') number = 16 * number + (c - 'A') + 10;
    else return false;
  }
  return true;
}

void endpoints(const ezb_zdo_active_ep_req_result_t *result, void *ctx) {
  auto rsp = result ? result->rsp : nullptr;
  unsigned addr = (uintptr_t)ctx;
  logEvent("zdo.endpoints", "addr=%04X err=%d status=%02X count=%u", addr,
           result ? (int)result->error : -1, rsp ? rsp->status : 0xFF, rsp ? rsp->active_ep_count : 0);
  if (!result || result->error || !rsp || rsp->status || !rsp->active_ep_list) return;
  for (unsigned i = 0; i < rsp->active_ep_count; ++i)
    logEvent("zdo.endpoint", "addr=%04X ep=%02X", addr, rsp->active_ep_list[i]);
}

void descriptor(const ezb_zdo_simple_desc_req_result_t *result, void *ctx) {
  auto rsp = result ? result->rsp : nullptr;
  unsigned addr = (uintptr_t)ctx >> 8, ep = (uintptr_t)ctx & 0xFF;
  logEvent("zdo.descriptor", "addr=%04X ep=%02X err=%d status=%02X", addr, ep,
           result ? (int)result->error : -1, rsp ? rsp->status : 0xFF);
  if (!result || result->error || !rsp || rsp->status || !rsp->length) return;
  const auto &d = rsp->desc;
  logEvent("zdo.device", "addr=%04X ep=%02X profile=%04X device=%04X in=%u out=%u",
           addr, d.ep_id, d.app_profile_id, d.app_device_id, d.app_input_cluster_count, d.app_output_cluster_count);
  if (!d.app_cluster_list) return;
  for (unsigned i = 0; i < d.app_input_cluster_count + d.app_output_cluster_count; ++i)
    logEvent("zdo.cluster", "addr=%04X ep=%02X role=%s id=%04X", addr, d.ep_id,
             i < d.app_input_cluster_count ? "server" : "client", d.app_cluster_list[i]);
}
}

void discoverEndpoint(const char *address) {
  unsigned addr = 0, ep = 0;
  size_t len = strlen(address);
  bool hasEp = len == 7 && address[4] == '/' && readHex(address+5, 2, ep) && ep >= 1 && ep <= 240;
  if ((len != 4 && !hasEp) || !readHex(address, 4, addr) || addr >= 0xFFF8) {
    logEvent("usb.error", "use discover AAAA or discover AAAA/EE (hex, unicast)");
    return;
  }
  ezb_err_t err;
  if (hasEp) {
    ezb_zdo_simple_desc_req_t req{};
    req.dst_nwk_addr = req.field.nwk_addr_of_interest = addr;
    req.field.endpoint = ep;
    req.cb = descriptor;
    req.user_ctx = (void *)(uintptr_t)((addr << 8) | ep);
    err = ezb_zdo_simple_desc_req(&req);
  } else {
    ezb_zdo_active_ep_req_t req{};
    req.dst_nwk_addr = req.field.nwk_addr_of_interest = addr;
    req.cb = endpoints;
    req.user_ctx = (void *)(uintptr_t)addr;
    err = ezb_zdo_active_ep_req(&req);
  }
  logEvent("zdo.request", "target=%s type=%s err=%d", address, hasEp ? "simple_descriptor" : "active_endpoints", (int)err);
}
