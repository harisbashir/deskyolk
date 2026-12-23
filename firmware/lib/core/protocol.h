#pragma once
// Protocol v1 between the companion and the board. See docs/protocol.md.
#include <cstddef>
#include <cstdint>

#include "bambu_model.h"
#include "printer_slot.h"

constexpr uint32_t kProtocolVersion = 1;

struct PcStats {
  float cpu_load;
  float cpu_temp;  // NAN if unknown
  float gpu_load;
  float gpu_temp;  // NAN if unknown
  uint32_t ram_used_mb, ram_total_mb, vram_used_mb, vram_total_mb;
  char gpu_name[32];
  float cpu_fan_rpm;  // NAN if unknown; 0 is a stopped fan
  float gpu_fan_rpm;
};

struct Media {
  char title[96];
  char artist[64];
  char app[24];
  bool playing;
  int32_t position_s, duration_s;  // -1 unknown
  uint8_t volume;
  uint32_t art_id;
};

struct AppSlot {
  uint8_t slot;
  char name[24];
  uint32_t icon_id;
};

struct AppList {
  uint8_t count;
  AppSlot slots[6];
};

struct ConfigMsg {
  // "printers" replaces the whole list. A config with only the old single
  // "moonraker" group (companion 0.3.x) is turned into a list here too.
  bool has_printers;
  PrinterList printers;
  bool has_brightness;
  uint8_t brightness;
  bool has_idle_dim;
  uint16_t idle_dim_s;
};

struct HelloMsg {
  uint32_t v;
  bool newer;  // client speaks a newer protocol than this firmware
  char client[32];
};

struct AuthMsg {
  char mac[65];
};

struct PairRequestMsg {
  char client[32];
};

struct PairConfirmMsg {
  char nonce[65];
  char mac[65];
};

struct OtaBeginMsg {
  uint32_t size;
  char sha256[65];
};

enum class WeatherKind : uint8_t { Clear, Partly, Cloudy, Fog, Drizzle, Rain, Snow, Storm };

// Time and weather from the PC. Temperatures are in the PC's chosen unit.
struct EnvMsg {
  int64_t now;           // unix seconds (UTC)
  int32_t utc_offset_s;  // local = now + offset; 0 if out of range
  bool h24;              // the PC's clock style
  bool has_wx;           // false when no city is set in the PC app
  float temp, hi, lo;
  WeatherKind kind;
  bool day;
  char place[32];
  uint32_t wx_age_s;  // seconds since the PC last fetched the weather; 0 if not sent
};

// One-tap PC actions (Home quick actions, Actions page).
enum class PcAction : uint8_t { None, Mic, Mute, Output, Lock, Sleep, Screenshot };
constexpr int kHomeActions = 3;

struct PcCtlMsg {
  bool has_mic;    // false: no microphone
  bool mic_muted;
  bool muted;      // speakers muted
  char out[40];    // default playback device name
  bool has_mac;    // for Wake-on-LAN
  uint8_t mac[6];
  PcAction home[kHomeActions];
};

enum class MsgType {
  Hello, Auth, PairRequest, PairConfirm, Stats, Media, Apps, Config, OtaBegin, OtaEnd, Bambu, Env, PcCtl, Unknown
};

struct ParsedMsg {
  MsgType type;
  int8_t slot;  // Bambu: the printer slot it describes; -1 none sent, -2 out of range
  union {
    HelloMsg hello;
    AuthMsg auth;
    PairRequestMsg pair_request;
    PairConfirmMsg pair_confirm;
    PcStats stats;
    ::Media media;
    AppList apps;
    ConfigMsg config;
    OtaBeginMsg ota_begin;
    BambuState bambu;
    EnvMsg env;
    PcCtlMsg pcctl;
  };
};

// Parses one text frame. Never crashes on bad input; returns Unknown for
// malformed JSON or an unknown "t".
MsgType protocol_parse(const char* json, size_t len, ParsedMsg& out);

// The list an old single-printer setup stands for: a Klipper printer when
// url is set, then one Bambu printer.
void protocol_legacy_printers(const char* url, const char* key, PrinterList& out);

// Writes {"t":"cmd","cmd":<cmd>} plus "slot" (app.launch) or "value" (others)
// when arg >= 0. Returns bytes written (without NUL), 0 if it does not fit.
size_t protocol_write_cmd(char* buf, size_t cap, const char* cmd, int32_t arg);

// Command the PC runs for an action ("pc.lock"); nullptr for None.
const char* pc_action_cmd(PcAction a);

// Wake-on-LAN magic packet: 6 × 0xFF then the MAC 16 times (102 bytes).
void wol_packet(const uint8_t mac[6], uint8_t out[102]);

// Binary frames: kind byte + 4-byte little-endian id + payload.
enum class FrameKind : uint8_t { Art = 0x01, Icon = 0x02, OtaChunk = 0x03 };
constexpr size_t kFrameHeaderLen = 5;
constexpr uint16_t kArtSize = 96;   // 96x96 RGB565
constexpr uint16_t kIconSize = 48;  // 48x48 RGB565

struct FrameHeader {
  FrameKind kind;
  uint32_t id;
  const uint8_t* payload;
  size_t payload_len;
};

bool protocol_frame_header(const uint8_t* data, size_t len, FrameHeader& out);

// Copies src into dst (cap bytes incl. NUL), cutting at a UTF-8 boundary.
void protocol_copy_utf8(char* dst, size_t cap, const char* src);
