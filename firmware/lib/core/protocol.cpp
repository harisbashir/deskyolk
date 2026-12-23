#include "protocol.h"

#include <ArduinoJson.h>

#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>

namespace {

struct TypeName {
  const char* name;
  MsgType type;
};

constexpr TypeName kTypes[] = {
    {"hello", MsgType::Hello},       {"auth", MsgType::Auth},     {"pair_request", MsgType::PairRequest},
    {"pair_confirm", MsgType::PairConfirm}, {"stats", MsgType::Stats}, {"media", MsgType::Media},
    {"apps", MsgType::Apps},         {"config", MsgType::Config}, {"ota_begin", MsgType::OtaBegin},
    {"ota_end", MsgType::OtaEnd},    {"bambu", MsgType::Bambu},
    {"env", MsgType::Env},           {"pcctl", MsgType::PcCtl},
};

MsgType type_of(const char* t) {
  if (!t) return MsgType::Unknown;
  for (const auto& e : kTypes)
    if (strcmp(e.name, t) == 0) return e.type;
  return MsgType::Unknown;
}

// Fields each message may carry; everything else is dropped while parsing so
// an oversized frame cannot grow the document.
void build_filter(MsgType type, JsonDocument& f) {
  f["t"] = true;
  switch (type) {
    case MsgType::Hello: f["v"] = true; f["client"] = true; break;
    case MsgType::Auth: f["mac"] = true; break;
    case MsgType::PairRequest: f["client"] = true; break;
    case MsgType::PairConfirm: f["nonce"] = true; f["mac"] = true; break;
    case MsgType::Stats:
      for (const char* k : {"cpu_load", "cpu_temp", "gpu_load", "gpu_temp", "gpu_name", "ram_used_mb",
                            "ram_total_mb", "vram_used_mb", "vram_total_mb", "cpu_fan_rpm", "gpu_fan_rpm"})
        f[k] = true;
      break;
    case MsgType::Media:
      for (const char* k : {"title", "artist", "app", "playing", "position", "duration", "volume", "art_id"})
        f[k] = true;
      break;
    case MsgType::Apps: {
      JsonObject a = f["apps"].add<JsonObject>();
      a["slot"] = true; a["name"] = true; a["icon_id"] = true;
      break;
    }
    case MsgType::Config:
    {
      f["moonraker"] = true; f["display"] = true;
      JsonObject pr = f["printers"].add<JsonObject>();
      pr["kind"] = true; pr["name"] = true; pr["url"] = true; pr["key"] = true;
    }
      break;
    case MsgType::OtaBegin: f["size"] = true; f["sha256"] = true; break;
    case MsgType::Bambu:
      for (const char* k : {"slot", "phase", "file", "pct", "remain_min", "layer", "layers", "nozzle", "nozzle_target", "bed",
                            "bed_target", "color", "error", "token_expired"})
        f[k] = true;
      break;
    case MsgType::Env:
      f["now"] = true; f["utc_offset_s"] = true; f["h24"] = true; f["wx"] = true;
      break;
    case MsgType::PcCtl:
      f["mic"] = true; f["muted"] = true; f["out"] = true; f["mac"] = true; f["home"] = true;
      break;
    default: break;
  }
}

WeatherKind weather_kind(const char* s) {
  const struct { const char* name; WeatherKind kind; } kKinds[] = {
      {"clear", WeatherKind::Clear},     {"partly", WeatherKind::Partly}, {"cloudy", WeatherKind::Cloudy},
      {"fog", WeatherKind::Fog},         {"drizzle", WeatherKind::Drizzle}, {"rain", WeatherKind::Rain},
      {"snow", WeatherKind::Snow},       {"storm", WeatherKind::Storm},
  };
  if (s)
    for (const auto& e : kKinds)
      if (strcmp(e.name, s) == 0) return e.kind;
  return WeatherKind::Cloudy;
}

PcAction pc_action(const char* s) {
  const struct { const char* name; PcAction a; } kActions[] = {
      {"mic", PcAction::Mic},   {"mute", PcAction::Mute},   {"output", PcAction::Output},
      {"lock", PcAction::Lock}, {"sleep", PcAction::Sleep}, {"screenshot", PcAction::Screenshot},
  };
  if (s)
    for (const auto& e : kActions)
      if (strcmp(e.name, s) == 0) return e.a;
  return PcAction::None;
}

int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// "AA:BB:CC:DD:EE:FF" or with '-'.
bool parse_mac(const char* s, uint8_t out[6]) {
  if (!s || strlen(s) != 17) return false;
  for (int i = 0; i < 6; ++i) {
    const int hi = hex_digit(s[i * 3]), lo = hex_digit(s[i * 3 + 1]);
    if (hi < 0 || lo < 0) return false;
    if (i < 5 && s[i * 3 + 2] != ':' && s[i * 3 + 2] != '-') return false;
    out[i] = static_cast<uint8_t>(hi << 4 | lo);
  }
  return true;
}

BambuPhase bambu_phase(const char* s) {
  if (!s) return BambuPhase::NotSetUp;
  const struct { const char* name; BambuPhase phase; } kPhases[] = {
      {"not_set_up", BambuPhase::NotSetUp}, {"offline", BambuPhase::Offline},   {"idle", BambuPhase::Idle},
      {"preparing", BambuPhase::Preparing}, {"printing", BambuPhase::Printing}, {"paused", BambuPhase::Paused},
      {"finished", BambuPhase::Finished},   {"failed", BambuPhase::Failed},
  };
  for (const auto& e : kPhases)
    if (strcmp(e.name, s) == 0) return e.phase;
  return BambuPhase::Idle;  // a newer companion's state: the printer is there, not printing
}

// "#RRGGBB" → 0xFFRRGGBB (alpha set so black isn't "none"); anything else → 0.
uint32_t bambu_color(const char* s) {
  if (!s || s[0] != '#' || strlen(s) != 7) return 0;
  for (int i = 1; i < 7; ++i)
    if (!isxdigit(static_cast<unsigned char>(s[i]))) return 0;
  return 0xFF000000u | static_cast<uint32_t>(strtoul(s + 1, nullptr, 16));
}

float num_or_nan(JsonVariantConst v) { return v.is<float>() ? v.as<float>() : NAN; }

template <size_t N>
void copy(char (&dst)[N], JsonVariantConst v) {
  protocol_copy_utf8(dst, N, v.is<const char*>() ? v.as<const char*>() : "");
}

uint8_t clamp_u8(JsonVariantConst v, uint8_t fallback) {
  if (!v.is<long>()) return fallback;
  long x = v.as<long>();
  return x < 0 ? 0 : x > 255 ? 255 : static_cast<uint8_t>(x);
}

}  // namespace

void protocol_copy_utf8(char* dst, size_t cap, const char* src) {
  if (!dst || cap == 0) return;
  if (!src) src = "";
  size_t len = strlen(src);
  size_t n = len < cap - 1 ? len : cap - 1;
  if (n < len)
    while (n > 0 && (static_cast<unsigned char>(src[n]) & 0xC0) == 0x80) --n;
  memcpy(dst, src, n);
  dst[n] = '\0';
}

void protocol_legacy_printers(const char* url, const char* key, PrinterList& out) {
  memset(&out, 0, sizeof out);
  if (url && *url) {
    PrinterSlot& k = out.slots[out.count++];
    k.kind = PrinterKind::Klipper;
    protocol_copy_utf8(k.name, sizeof k.name, "Klipper");
    protocol_copy_utf8(k.url, sizeof k.url, url);
    protocol_copy_utf8(k.key, sizeof k.key, key ? key : "");
  }
  PrinterSlot& b = out.slots[out.count++];
  b.kind = PrinterKind::Bambu;
  protocol_copy_utf8(b.name, sizeof b.name, "Bambu");
}

MsgType protocol_parse(const char* json, size_t len, ParsedMsg& out) {
  out.type = MsgType::Unknown;
  out.slot = -1;
  if (!json || len == 0) return MsgType::Unknown;

  JsonDocument head_filter;
  head_filter["t"] = true;
  JsonDocument head;
  if (deserializeJson(head, json, len, DeserializationOption::Filter(head_filter)) ||
      !head.is<JsonObject>())
    return MsgType::Unknown;
  MsgType type = type_of(head["t"].as<const char*>());
  if (type == MsgType::Unknown) return MsgType::Unknown;

  JsonDocument filter;
  build_filter(type, filter);
  JsonDocument doc;
  if (deserializeJson(doc, json, len, DeserializationOption::Filter(filter))) return MsgType::Unknown;

  switch (type) {
    case MsgType::Hello: {
      HelloMsg& h = out.hello;
      memset(&h, 0, sizeof h);
      h.v = doc["v"] | 1u;
      h.newer = h.v > kProtocolVersion;
      copy(h.client, doc["client"]);
      break;
    }
    case MsgType::Auth:
      memset(&out.auth, 0, sizeof out.auth);
      copy(out.auth.mac, doc["mac"]);
      break;
    case MsgType::PairRequest:
      memset(&out.pair_request, 0, sizeof out.pair_request);
      copy(out.pair_request.client, doc["client"]);
      break;
    case MsgType::PairConfirm:
      memset(&out.pair_confirm, 0, sizeof out.pair_confirm);
      copy(out.pair_confirm.nonce, doc["nonce"]);
      copy(out.pair_confirm.mac, doc["mac"]);
      break;
    case MsgType::Stats: {
      PcStats& s = out.stats;
      memset(&s, 0, sizeof s);
      s.cpu_load = doc["cpu_load"] | 0.0f;
      s.cpu_temp = num_or_nan(doc["cpu_temp"]);
      s.gpu_load = doc["gpu_load"] | 0.0f;
      s.gpu_temp = num_or_nan(doc["gpu_temp"]);
      s.ram_used_mb = doc["ram_used_mb"] | 0u;
      s.ram_total_mb = doc["ram_total_mb"] | 0u;
      s.vram_used_mb = doc["vram_used_mb"] | 0u;
      s.vram_total_mb = doc["vram_total_mb"] | 0u;
      copy(s.gpu_name, doc["gpu_name"]);
      s.cpu_fan_rpm = num_or_nan(doc["cpu_fan_rpm"]);
      s.gpu_fan_rpm = num_or_nan(doc["gpu_fan_rpm"]);
      break;
    }
    case MsgType::Media: {
      ::Media& m = out.media;
      memset(&m, 0, sizeof m);
      copy(m.title, doc["title"]);
      copy(m.artist, doc["artist"]);
      copy(m.app, doc["app"]);
      m.playing = doc["playing"] | false;
      m.position_s = doc["position"].is<long>() ? doc["position"].as<int32_t>() : -1;
      m.duration_s = doc["duration"].is<long>() ? doc["duration"].as<int32_t>() : -1;
      m.volume = clamp_u8(doc["volume"], 0);
      if (m.volume > 100) m.volume = 100;
      m.art_id = doc["art_id"] | 0u;
      break;
    }
    case MsgType::Apps: {
      AppList& a = out.apps;
      memset(&a, 0, sizeof a);
      for (JsonObjectConst e : doc["apps"].as<JsonArrayConst>()) {
        if (a.count >= 6) break;
        AppSlot& s = a.slots[a.count++];
        s.slot = clamp_u8(e["slot"], a.count - 1);
        copy(s.name, e["name"]);
        s.icon_id = e["icon_id"] | 0u;
      }
      break;
    }
    case MsgType::Config: {
      ConfigMsg& c = out.config;
      memset(&c, 0, sizeof c);
      JsonArrayConst list = doc["printers"];
      JsonObjectConst mr = doc["moonraker"];
      if (list) {
        c.has_printers = true;
        for (JsonObjectConst e : list) {
          if (c.printers.count >= kMaxPrinters) break;
          const PrinterKind kind = printer_kind(e["kind"].as<const char*>());
          if (kind == PrinterKind::None) continue;  // a kind this firmware doesn't know
          PrinterSlot& s = c.printers.slots[c.printers.count++];
          s.kind = kind;
          copy(s.name, e["name"]);
          copy(s.url, e["url"]);
          copy(s.key, e["key"]);
        }
      } else if (mr) {
        // 0.3.x companion: one Klipper printer (when set) and one Bambu.
        c.has_printers = true;
        protocol_legacy_printers(mr["url"].as<const char*>(), mr["key"].as<const char*>(), c.printers);
      }
      JsonObjectConst d = doc["display"];
      if (d["brightness"].is<long>()) {
        c.has_brightness = true;
        c.brightness = clamp_u8(d["brightness"], 200);
      }
      if (d["idle_dim_s"].is<long>()) {
        long s = d["idle_dim_s"].as<long>();
        c.has_idle_dim = true;
        c.idle_dim_s = s < 0 ? 0 : s > 65535 ? 65535 : static_cast<uint16_t>(s);
      }
      break;
    }
    case MsgType::OtaBegin:
      memset(&out.ota_begin, 0, sizeof out.ota_begin);
      out.ota_begin.size = doc["size"] | 0u;
      copy(out.ota_begin.sha256, doc["sha256"]);
      break;
    case MsgType::Bambu: {
      BambuState& b = out.bambu;
      bambu_reset(b);
      if (doc["slot"].is<long>()) {
        const long slot = doc["slot"].as<long>();
        out.slot = slot >= 0 && slot < kMaxPrinters ? static_cast<int8_t>(slot) : -2;  // -2: bad, dropped
      }
      b.phase = bambu_phase(doc["phase"].as<const char*>());
      copy(b.filename, doc["file"]);
      b.percent = doc["pct"] | 0;
      b.remaining_min = doc["remain_min"] | 0;
      b.layer = doc["layer"] | 0;
      b.layer_total = doc["layers"] | 0;
      b.nozzle = doc["nozzle"] | 0.0f;
      b.nozzle_target = doc["nozzle_target"] | 0.0f;
      b.bed = doc["bed"] | 0.0f;
      b.bed_target = doc["bed_target"] | 0.0f;
      b.ams_color = bambu_color(doc["color"].as<const char*>());
      copy(b.error, doc["error"]);
      b.token_expired = doc["token_expired"] | false;
      break;
    }
    case MsgType::Env: {
      EnvMsg& e = out.env;
      memset(&e, 0, sizeof e);
      e.now = doc["now"] | static_cast<int64_t>(0);
      const long off = doc["utc_offset_s"] | 0L;
      e.utc_offset_s = off < -18 * 3600 || off > 18 * 3600 ? 0 : static_cast<int32_t>(off);
      e.h24 = doc["h24"] | true;
      JsonObjectConst wx = doc["wx"];
      if (wx) {
        e.has_wx = true;
        e.temp = wx["temp"] | 0.0f;
        e.hi = wx["hi"] | 0.0f;
        e.lo = wx["lo"] | 0.0f;
        e.kind = weather_kind(wx["kind"].as<const char*>());
        e.day = wx["day"] | true;
        copy(e.place, wx["place"]);
        const long age = wx["age"] | 0L;
        e.wx_age_s = age > 0 ? static_cast<uint32_t>(age) : 0;
      }
      break;
    }
    case MsgType::PcCtl: {
      PcCtlMsg& p = out.pcctl;
      memset(&p, 0, sizeof p);
      p.has_mic = doc["mic"].is<bool>();
      p.mic_muted = doc["mic"] | false;
      p.muted = doc["muted"] | false;
      copy(p.out, doc["out"]);
      p.has_mac = parse_mac(doc["mac"].as<const char*>(), p.mac);
      JsonArrayConst home = doc["home"].as<JsonArrayConst>();
      if (home) {
        for (int i = 0; i < kHomeActions; ++i) p.home[i] = pc_action(home[i].as<const char*>());
      } else {
        p.home[0] = PcAction::Mic;
        p.home[1] = PcAction::Output;
        p.home[2] = PcAction::Lock;
      }
      break;
    }
    default: break;
  }
  out.type = type;
  return type;
}

size_t protocol_write_cmd(char* buf, size_t cap, const char* cmd, int32_t arg) {
  if (!buf || cap == 0 || !cmd) return 0;
  int n;
  if (arg < 0)
    n = snprintf(buf, cap, R"({"t":"cmd","cmd":"%s"})", cmd);
  else
    n = snprintf(buf, cap, R"({"t":"cmd","cmd":"%s","%s":%ld})", cmd,
                 strcmp(cmd, "app.launch") == 0 ? "slot" : "value", static_cast<long>(arg));
  if (n < 0 || static_cast<size_t>(n) >= cap) {
    buf[0] = '\0';
    return 0;
  }
  return static_cast<size_t>(n);
}

const char* pc_action_cmd(PcAction a) {
  switch (a) {
    case PcAction::Mic: return "pc.mic_toggle";
    case PcAction::Mute: return "pc.mute_toggle";
    case PcAction::Output: return "pc.output_next";
    case PcAction::Lock: return "pc.lock";
    case PcAction::Sleep: return "pc.sleep";
    case PcAction::Screenshot: return "pc.screenshot";
    default: return nullptr;
  }
}

void wol_packet(const uint8_t mac[6], uint8_t out[102]) {
  memset(out, 0xFF, 6);
  for (int r = 0; r < 16; ++r) memcpy(out + 6 + r * 6, mac, 6);
}

bool protocol_frame_header(const uint8_t* data, size_t len, FrameHeader& out) {
  if (!data || len < kFrameHeaderLen) return false;
  if (data[0] < 0x01 || data[0] > 0x03) return false;
  out.kind = static_cast<FrameKind>(data[0]);
  out.id = static_cast<uint32_t>(data[1]) | static_cast<uint32_t>(data[2]) << 8 |
           static_cast<uint32_t>(data[3]) << 16 | static_cast<uint32_t>(data[4]) << 24;
  out.payload = data + kFrameHeaderLen;
  out.payload_len = len - kFrameHeaderLen;
  return true;
}
