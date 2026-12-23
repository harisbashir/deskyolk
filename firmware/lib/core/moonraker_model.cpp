#include "moonraker_model.h"

#include <ArduinoJson.h>

#include <cmath>
#include <cstdlib>
#include <cstring>

namespace {

template <size_t N>
void copy_utf8(char (&dst)[N], const char* src) {
  if (!src) src = "";
  size_t len = strlen(src);
  size_t n = len < N - 1 ? len : N - 1;
  // Don't end in half a character: step back to a code point start.
  if (n < len)
    while (n > 0 && (static_cast<unsigned char>(src[n]) & 0xC0) == 0x80) --n;
  memcpy(dst, src, n);
  dst[n] = '\0';
}

uint8_t print_state_from(const char* s) {
  if (!s) return 0;
  if (!strcmp(s, "standby")) return uint8_t(PrintPhase::Standby);
  if (!strcmp(s, "printing")) return uint8_t(PrintPhase::Printing);
  if (!strcmp(s, "paused")) return uint8_t(PrintPhase::Paused);
  if (!strcmp(s, "complete")) return uint8_t(PrintPhase::Complete);
  if (!strcmp(s, "cancelled")) return uint8_t(PrintPhase::Cancelled);
  if (!strcmp(s, "error")) return uint8_t(PrintPhase::Error);
  return 0;
}

uint8_t klippy_from(const char* s) {
  if (!s) return 0;
  if (!strcmp(s, "ready")) return 1;
  if (!strcmp(s, "startup")) return 2;
  if (!strcmp(s, "error") || !strcmp(s, "shutdown")) return 3;
  return 0;
}

void derive_phase(PrinterState& st) {
  if (st.klippy == 2) st.phase = PrintPhase::Startup;
  else if (st.klippy == 3) st.phase = PrintPhase::Error;
  else if (st.print_state) st.phase = PrintPhase(st.print_state);
  else if (st.klippy == 1) st.phase = PrintPhase::Standby;
}

void update_eta(PrinterState& st) {
  if (st.progress > 0.01f && st.elapsed_s >= 0)
    st.eta_s = int32_t(lroundf(float(st.elapsed_s) / st.progress - float(st.elapsed_s)));
  else
    st.eta_s = -1;
}

void update_mask(PrinterState& st, JsonArrayConst excluded) {
  st.excluded_mask = 0;
  for (const char* name : excluded) {
    if (!name) continue;
    for (int i = 0; i < st.object_count; i++)
      if (!strcmp(st.objects[i], name)) st.excluded_mask |= uint16_t(1u << i);
  }
}

// Whitelist so polygons and other bulk never reach the document.
void build_status_filter(JsonObject f) {
  JsonObject ps = f["print_stats"].to<JsonObject>();
  ps["filename"] = true;
  ps["print_duration"] = true;
  ps["state"] = true;
  ps["message"] = true;
  ps["info"]["current_layer"] = true;
  ps["info"]["total_layer"] = true;
  f["virtual_sdcard"]["progress"] = true;
  f["display_status"]["message"] = true;
  f["extruder"]["temperature"] = true;
  f["extruder"]["target"] = true;
  f["heater_bed"]["temperature"] = true;
  f["heater_bed"]["target"] = true;
  f["fan"]["speed"] = true;
  JsonObject gm = f["gcode_move"].to<JsonObject>();
  gm["speed_factor"] = true;
  gm["extrude_factor"] = true;
  gm["homing_origin"] = true;
  f["toolhead"]["homed_axes"] = true;
  f["idle_timeout"]["state"] = true;
  JsonObject eo = f["exclude_object"].to<JsonObject>();
  eo["objects"][0]["name"] = true;
  eo["excluded_objects"] = true;
  f["filament_switch_sensor filament_sensor"]["filament_detected"] = true;
  f["webhooks"]["state"] = true;
  f["webhooks"]["state_message"] = true;
}

void apply(PrinterState& st, JsonObjectConst s) {
  if (JsonObjectConst ps = s["print_stats"]) {
    if (ps["filename"].is<const char*>()) copy_utf8(st.filename, ps["filename"].as<const char*>());
    if (ps["print_duration"].is<float>()) st.elapsed_s = int32_t(ps["print_duration"].as<float>());
    if (ps["state"].is<const char*>()) st.print_state = print_state_from(ps["state"]);
    if (ps["message"].is<const char*>() && *ps["message"].as<const char*>())
      copy_utf8(st.message, ps["message"].as<const char*>());
    if (JsonObjectConst info = ps["info"]) {  // Moonraker sends the whole dict; null = unknown
      st.layer = info["current_layer"] | 0;
      st.layer_total = info["total_layer"] | 0;
    }
  }
  if (s["virtual_sdcard"]["progress"].is<float>()) st.progress = s["virtual_sdcard"]["progress"];
  if (s["display_status"]["message"].is<const char*>()) copy_utf8(st.message, s["display_status"]["message"]);
  if (JsonObjectConst e = s["extruder"]) {
    if (e["temperature"].is<float>()) st.nozzle = e["temperature"];
    if (e["target"].is<float>()) st.nozzle_target = e["target"];
  }
  if (JsonObjectConst b = s["heater_bed"]) {
    if (b["temperature"].is<float>()) st.bed = b["temperature"];
    if (b["target"].is<float>()) st.bed_target = b["target"];
  }
  if (s["fan"]["speed"].is<float>()) st.fan = s["fan"]["speed"];
  if (JsonObjectConst gm = s["gcode_move"]) {
    if (gm["speed_factor"].is<float>()) st.speed_pct = int(lroundf(gm["speed_factor"].as<float>() * 100));
    if (gm["extrude_factor"].is<float>()) st.flow_pct = int(lroundf(gm["extrude_factor"].as<float>() * 100));
    if (gm["homing_origin"][2].is<float>()) st.z_offset = gm["homing_origin"][2];
  }
  if (s["toolhead"]["homed_axes"].is<const char*>()) {
    const char* h = s["toolhead"]["homed_axes"];
    st.homed_x = strchr(h, 'x') != nullptr;
    st.homed_y = strchr(h, 'y') != nullptr;
    st.homed_z = strchr(h, 'z') != nullptr;
  }
  if (s["idle_timeout"]["state"].is<const char*>()) st.busy = !strcmp(s["idle_timeout"]["state"], "Printing");
  if (JsonObjectConst eo = s["exclude_object"]) {
    if (JsonArrayConst objs = eo["objects"]) {
      st.object_count = 0;
      for (JsonObjectConst o : objs) {
        if (st.object_count >= kMaxObjects) break;
        copy_utf8(st.objects[st.object_count++], o["name"] | "");
      }
      update_mask(st, JsonArrayConst());
    }
    if (JsonArrayConst ex = eo["excluded_objects"]) update_mask(st, ex);
  }
  JsonVariantConst fs = s["filament_switch_sensor filament_sensor"]["filament_detected"];
  if (fs.is<bool>()) st.filament_present = fs;
  if (JsonObjectConst wh = s["webhooks"]) {
    if (wh["state"].is<const char*>()) st.klippy = klippy_from(wh["state"]);
    if (st.klippy == 3 && wh["state_message"].is<const char*>()) copy_utf8(st.message, wh["state_message"]);
  }
  update_eta(st);
  derive_phase(st);
}

}  // namespace

void moonraker_reset(PrinterState& st) {
  memset(&st, 0, sizeof st);
  st.phase = PrintPhase::Offline;
  st.elapsed_s = -1;
  st.eta_s = -1;
  st.speed_pct = 100;
  st.flow_pct = 100;
}

bool moonraker_merge(PrinterState& st, const char* json, size_t len) {
  if (!json || len == 0) return false;
  size_t i = 0;
  while (i < len && (json[i] == ' ' || json[i] == '\n' || json[i] == '\r' || json[i] == '\t')) i++;
  if (i == len) return false;
  const bool array = json[i] == '[';

  JsonDocument filter;
  if (array) {
    build_status_filter(filter[0].to<JsonObject>());
  } else {
    build_status_filter(filter["status"].to<JsonObject>());
    build_status_filter(filter.as<JsonObject>());
  }
  JsonDocument doc;
  if (deserializeJson(doc, json, len, DeserializationOption::Filter(filter))) return false;

  JsonObjectConst status;
  if (array) status = doc[0];
  else if (doc["status"].is<JsonObjectConst>()) status = doc["status"];
  else status = doc.as<JsonObjectConst>();
  if (status) apply(st, status);
  return true;
}

bool moonraker_parse_url(const char* url, MoonrakerUrl& out) {
  if (!url || !*url) return false;
  const char* p = url;
  bool scheme = false;
  if (!strncmp(p, "http://", 7)) p += 7, scheme = true;
  else if (!strncmp(p, "ws://", 5)) p += 5, scheme = true;
  else if (strstr(p, "://")) return false;  // https, wss, anything else
  size_t n = strcspn(p, ":/");
  if (n == 0 || n >= sizeof out.host) return false;
  memcpy(out.host, p, n);
  out.host[n] = '\0';
  out.port = scheme ? 80 : 7125;
  if (p[n] == ':') {
    char* end = nullptr;
    long port = strtol(p + n + 1, &end, 10);
    if (end == p + n + 1 || port <= 0 || port > 65535 || (*end && *end != '/')) return false;
    out.port = uint16_t(port);
  }
  return true;
}
