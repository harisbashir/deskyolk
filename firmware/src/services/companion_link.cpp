#include "services/companion_link.h"

#include <Arduino.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <esp_random.h>

#include <atomic>
#include <cstring>

#include "assembler.h"
#include "bus.h"
#include "hal/display.h"
#include "pairing.h"
#include "protocol.h"
#include "serial_bin.h"
#include "hal/backlight.h"
#include "services/bambu.h"
#include "services/env.h"
#include "services/pc_ctl.h"
#include "debug/debug_tools.h"
#include "services/printers.h"
#include "services/ota.h"
#include "services/settings.h"

namespace {

constexpr uint16_t kPort = 81;
constexpr size_t kMaxText = 4096;
constexpr size_t kMaxBinary = kFrameHeaderLen + kArtSize * kArtSize * 2;
constexpr uint32_t kPairWindowMs = 120000;
constexpr uint32_t kIdleTimeoutMs = 15000;  // companion sends stats every second
constexpr int kMaxPairFailures = 3;

enum class Transport : uint8_t { None, Ws, Usb };
enum class EvKind : uint8_t { Connect, Disconnect, Text, Binary, ImageSaved };

struct Event {
  EvKind kind;
  uint32_t client;
  uint8_t* data;  // malloc'd, freed by the loop
  size_t len;     // ImageSaved: the image's id
  FrameKind image = FrameKind::Art;  // ImageSaved: which kind
};

AsyncWebServer* g_server = nullptr;
AsyncWebSocket* g_ws = nullptr;
QueueHandle_t g_queue = nullptr;
bool g_fs_ok = false;

struct Session {
  Transport transport = Transport::None;
  uint32_t client = 0;
  bool authed = false;
  char nonce[33] = {};
  uint32_t last_rx_ms = 0;
} g_session;

struct Pairing {
  uint32_t code = 0;
  uint32_t deadline_ms = 0;
} g_pair;
// Wrong guesses survive new codes and reconnects; only a success or a
// lockout clears them, so guesses can't be reset by asking again.
int g_pair_failures = 0;
PairThrottle g_pair_throttle;

LinkState g_link{};
ParsedMsg g_msg;  // ~1.3 KB: keep it off the loop task's stack

char* g_line = nullptr;  // kMaxText + 1, on the heap: static DRAM is full
size_t g_line_len = 0;
bool g_line_overflow = false;
BinAssembler g_usb_bin(kMaxBinary);  // binary frames arriving as base64 lines over USB

// ---- async_tcp task side: copy frames into the queue ------------------------

void post(EvKind kind, uint32_t client, const uint8_t* data, size_t len) {
  Event ev{kind, client, nullptr, len};
  if (len) {
    ev.data = static_cast<uint8_t*>(malloc(len + 1));
    if (!ev.data) return;
    memcpy(ev.data, data, len);
    ev.data[len] = 0;
  }
  if (xQueueSend(g_queue, &ev, 0) != pdTRUE) free(ev.data);
}

FrameAssembler g_asm(kMaxBinary);

// The authenticated Wi-Fi client (0: none), kept by the loop for the async_tcp task.
std::atomic<uint32_t> g_image_client{0};

// Art and icon frames (up to 18 KB) go straight to flash as their TCP chunks
// arrive: heap is too fragmented to hold a whole one. A finished image is renamed
// into place, so readers never see half of it, and announced to the loop.
struct ImageRx {
  uint32_t client = 0;  // 0: idle
  File file;
  FrameKind kind = FrameKind::Art;
  uint8_t head[kFrameHeaderLen] = {};
  size_t want = 0;  // whole frame, header included
  size_t have = 0;
} g_img;

constexpr const char* kImageTmp = "/icons/incoming.tmp";

void image_abort() {
  if (!g_img.client) return;
  g_img.file.close();
  LittleFS.remove(kImageTmp);
  g_img.client = 0;
}

void image_finish() {
  g_img.file.close();
  g_img.client = 0;
  uint32_t id = uint32_t(g_img.head[1]) | uint32_t(g_img.head[2]) << 8 | uint32_t(g_img.head[3]) << 16 |
                uint32_t(g_img.head[4]) << 24;
  char path[32];
  if (g_img.kind == FrameKind::Art) strlcpy(path, "/art/current.bin", sizeof path);
  else snprintf(path, sizeof path, "/icons/%lu.bin", static_cast<unsigned long>(id));
  LittleFS.remove(path);
  if (!LittleFS.rename(kImageTmp, path)) {
    LittleFS.remove(kImageTmp);
    return;
  }
  Event ev{EvKind::ImageSaved, 0, nullptr, id, g_img.kind};
  xQueueSend(g_queue, &ev, 0);
}

// Returns false if the frame isn't an image (an OTA chunk): the caller assembles it.
bool image_feed(uint32_t client, const AwsFrameInfo& info, const uint8_t* data, size_t len) {
  if (info.index == 0) {
    image_abort();
    if (len == 0 || data[0] == uint8_t(FrameKind::OtaChunk)) return false;
    if (!g_fs_ok || client != g_image_client.load() || !info.final || info.num != 0) return true;
    size_t pixels = data[0] == uint8_t(FrameKind::Art)    ? size_t(kArtSize) * kArtSize * 2
                    : data[0] == uint8_t(FrameKind::Icon) ? size_t(kIconSize) * kIconSize * 2
                                                          : 0;
    if (!pixels || info.len != kFrameHeaderLen + pixels) return true;
    g_img.file = LittleFS.open(kImageTmp, "w");
    if (!g_img.file) return true;
    g_img.client = client;
    g_img.kind = FrameKind(data[0]);
    g_img.want = info.len;
    g_img.have = 0;
  } else if (info.index != g_img.have) {
    image_abort();
    return true;
  }
  size_t take = len < g_img.want - g_img.have ? len : g_img.want - g_img.have;
  const uint8_t* p = data;
  while (take && g_img.have < kFrameHeaderLen) {  // the header may straddle chunks
    g_img.head[g_img.have++] = *p++;
    --take;
  }
  if (take && g_img.file.write(p, take) != take) {
    image_abort();
    return true;
  }
  g_img.have += take;
  if (g_img.have == g_img.want) image_finish();
  return true;
}

void post_owned(EvKind kind, uint32_t client, uint8_t* data, size_t len) {
  Event ev{kind, client, data, len};
  if (xQueueSend(g_queue, &ev, 0) != pdTRUE) free(data);
}

void on_ws_event(AsyncWebSocket*, AsyncWebSocketClient* c, AwsEventType type, void* arg, uint8_t* data, size_t len) {
  switch (type) {
    case WS_EVT_CONNECT: post(EvKind::Connect, c->id(), nullptr, 0); break;
    case WS_EVT_DISCONNECT:
      g_asm.reset(c->id());
      if (g_img.client == c->id()) image_abort();
      post(EvKind::Disconnect, c->id(), nullptr, 0);
      break;
    case WS_EVT_DATA: {
      // Large frames arrive in TCP-sized chunks; only single-frame messages
      // are accepted (see docs/protocol.md).
      auto* info = static_cast<AwsFrameInfo*>(arg);
      if (info->opcode == WS_BINARY && (info->index == 0 || g_img.client == c->id()) &&
          image_feed(c->id(), *info, data, len))
        break;
      Assembled msg;
      if (!g_asm.feed(c->id(), info->final, info->num, info->index, info->len, data, len, msg)) break;
      if (info->opcode == WS_TEXT && msg.len <= kMaxText) post_owned(EvKind::Text, msg.client, msg.data, msg.len);
      else if (info->opcode == WS_BINARY) post_owned(EvKind::Binary, msg.client, msg.data, msg.len);
      else free(msg.data);
      break;
    }
    default: break;
  }
}

// ---- loop side ---------------------------------------------------------------

void publish_link() {
  g_link.connected = g_session.transport != Transport::None;
  g_link.authed = g_session.authed;
  g_link.usb = g_session.transport == Transport::Usb;
  g_link.pair_code = g_pair.code;
  g_link.pair_deadline_ms = g_pair.deadline_ms;
  if (g_pair.code) backlight_activity();  // the code must be readable
  bus_publish(Topic::Link, &g_link);
}

void send_raw(const char* json) {
  if (g_session.transport == Transport::Ws) {
    g_ws->text(g_session.client, json);
  } else if (g_session.transport == Transport::Usb) {
    Serial.print(json);
    Serial.print('\n');
  }
}

void send_error(const char* code) {
  char buf[48];
  snprintf(buf, sizeof buf, R"({"t":"error","code":"%s"})", code);
  send_raw(buf);
}

void send_state() {
  char buf[128];
  snprintf(buf, sizeof buf, R"({"t":"state","fw":"%s","rssi":%d,"uptime_s":%lu,"heap":%lu})", DB_VERSION,
           WiFi.isConnected() ? WiFi.RSSI() : 0, static_cast<unsigned long>(millis() / 1000),
           static_cast<unsigned long>(ESP.getFreeHeap()));
  send_raw(buf);
}

uint32_t g_restart_at = 0;

// Sent after ota_begin and after every chunk: the companion sends the next
// chunk only when it sees this, so the link's event queue never overflows.
void send_ota_progress() {
  char buf[64];
  snprintf(buf, sizeof buf, R"({"t":"ota_progress","pct":%d})", ota_percent());
  send_raw(buf);
}

void clear_pairing() {
  g_pair = Pairing{};
}

void start_session(Transport t, uint32_t client) {
  g_session = Session{};
  g_session.transport = t;
  g_session.client = client;
  g_session.last_rx_ms = millis();
  uint8_t r[16];
  esp_fill_random(r, sizeof r);
  for (int i = 0; i < 16; ++i) snprintf(g_session.nonce + i * 2, 3, "%02x", r[i]);
  char buf[160];
  snprintf(buf, sizeof buf, R"({"t":"hello","v":%lu,"fw":"%s","nonce":"%s","paired":%s})",
           static_cast<unsigned long>(kProtocolVersion), DB_VERSION, g_session.nonce,
           settings().paired ? "true" : "false");
  send_raw(buf);
  publish_link();
}

void end_session() {
  ota_abort();
  g_usb_bin.reset();
  if (g_session.transport == Transport::Ws) g_ws->close(g_session.client);
  g_session = Session{};
  clear_pairing();
  publish_link();
  bambu_link_lost();
}

void authenticate(const char* reply) {
  g_session.authed = true;
  clear_pairing();
  send_raw(reply);
  send_state();
  publish_link();
}

void apply_config(const ConfigMsg& c) {
  Settings& s = settings();
  if (c.has_printers) printers_set(c.printers);
  if (c.has_brightness) {
    s.brightness = c.brightness;
    backlight_set_level(c.brightness);
  }
  if (c.has_idle_dim) s.idle_dim_s = c.idle_dim_s;
  settings_save();
}

void handle_text(const char* json, size_t len) {
  g_session.last_rx_ms = millis();
  MsgType type = protocol_parse(json, len, g_msg);

  switch (type) {
    case MsgType::Hello: return;  // our hello went out on connect
    case MsgType::Auth:
      if (settings().paired && pairing_check(settings().pair_key, g_session.nonce, g_msg.auth.mac))
        authenticate(R"({"t":"auth_ok"})");
      else
        send_error("unauthorized");
      return;
    case MsgType::PairRequest: {
      if (!g_pair_throttle.allowed(millis())) {
        send_error("try_later");
        return;
      }
      g_pair.code = pairing_new_code([] { return esp_random(); });
      g_pair.deadline_ms = millis() + kPairWindowMs;
      char buf[64];
      snprintf(buf, sizeof buf, R"({"t":"pair_code","digits":6,"expires_s":%lu})",
               static_cast<unsigned long>(kPairWindowMs / 1000));
      send_raw(buf);
      publish_link();
      return;
    }
    case MsgType::PairConfirm: {
      uint8_t key[32];
      bool ok = g_pair.code != 0 && pairing_derive_key(g_pair.code, g_msg.pair_confirm.nonce, key) &&
                pairing_check(key, g_session.nonce, g_msg.pair_confirm.mac);
      if (!ok) {
        send_error("unauthorized");
        if (g_pair.code && ++g_pair_failures >= kMaxPairFailures) {
          g_pair_failures = 0;
          g_pair_throttle.burned(millis());
          clear_pairing();
          publish_link();
        }
        return;
      }
      memcpy(settings().pair_key, key, sizeof key);
      settings().paired = true;
      settings_save();
      g_pair_failures = 0;
      g_pair_throttle.reset();
      authenticate(R"({"t":"paired"})");
      return;
    }
    default: break;
  }

  if (!g_session.authed) {
    send_error("unauthorized");
    return;
  }
  switch (type) {
    case MsgType::Stats: bus_publish(Topic::PcStats, &g_msg.stats); break;
    case MsgType::Media: bus_publish(Topic::Media, &g_msg.media); break;
    case MsgType::Apps: bus_publish(Topic::Apps, &g_msg.apps); break;
    case MsgType::Config: apply_config(g_msg.config); break;
    case MsgType::Bambu:
      if (g_msg.slot >= -1) bambu_set(g_msg.slot, g_msg.bambu);
      break;
    case MsgType::Env: env_set(g_msg.env); break;
    case MsgType::PcCtl: pc_ctl_set(g_msg.pcctl); break;
    case MsgType::OtaBegin:
      if (!ota_begin_session(g_msg.ota_begin.size, g_msg.ota_begin.sha256)) {
        send_error("bad_message");
        break;
      }
      send_ota_progress();
      break;
    case MsgType::OtaEnd:
      if (!ota_finish()) {
        send_error("bad_message");
        break;
      }
      send_raw(R"({"t":"ota_done"})");
      g_restart_at = millis() + 500;  // let the reply leave before rebooting
      break;
    default:
      send_error("bad_message");
      break;
  }
}

bool write_file(const char* path, const uint8_t* data, size_t len) {
  if (!g_fs_ok) return false;
  File f = LittleFS.open(path, "w", true);
  if (!f) return false;
  bool ok = f.write(data, len) == len;
  f.close();
  return ok;
}

void handle_binary(const uint8_t* data, size_t len) {
  g_session.last_rx_ms = millis();
  if (!g_session.authed) {
    send_error("unauthorized");
    return;
  }
  FrameHeader h;
  if (!protocol_frame_header(data, len, h)) return;
  if (h.kind == FrameKind::OtaChunk) {
    if (h.payload_len <= 4096 && ota_write(h.id, h.payload, h.payload_len)) send_ota_progress();
    else send_error("bad_message");
    return;
  }
  if (h.kind == FrameKind::Art && h.payload_len == size_t(kArtSize) * kArtSize * 2) {
    if (write_file("/art/current.bin", h.payload, h.payload_len)) {
      ImageReady img{h.id};
      bus_publish(Topic::MediaArt, &img);
    }
  } else if (h.kind == FrameKind::Icon && h.payload_len == size_t(kIconSize) * kIconSize * 2) {
    char path[32];
    snprintf(path, sizeof path, "/icons/%lu.bin", static_cast<unsigned long>(h.id));
    if (write_file(path, h.payload, h.payload_len)) {
      ImageReady img{h.id};
      bus_publish(Topic::AppIcon, &img);
    }
  }
}

void handle_event(const Event& ev) {
  switch (ev.kind) {
    case EvKind::Connect:
      if (g_session.transport != Transport::None && g_session.authed) {
        g_ws->text(ev.client, R"({"t":"error","code":"busy"})");
        g_ws->close(ev.client);
        return;
      }
      // An unauthenticated session (or USB) gives way to the newcomer.
      if (g_session.transport == Transport::Ws) g_ws->close(g_session.client);
      start_session(Transport::Ws, ev.client);
      return;
    case EvKind::Disconnect:
      if (g_session.transport == Transport::Ws && g_session.client == ev.client) {
        ota_abort();
        g_session = Session{};
        clear_pairing();
        publish_link();
      }
      return;
    case EvKind::Text:
      if (g_session.transport == Transport::Ws && g_session.client == ev.client)
        handle_text(reinterpret_cast<const char*>(ev.data), ev.len);
      return;
    case EvKind::Binary:
      if (g_session.transport == Transport::Ws && g_session.client == ev.client) handle_binary(ev.data, ev.len);
      return;
    case EvKind::ImageSaved: {
      ImageReady img{uint32_t(ev.len)};
      bus_publish(ev.image == FrameKind::Art ? Topic::MediaArt : Topic::AppIcon, &img);
      return;
    }
  }
}

void handle_usb_line(const char* line, size_t len) {
  if (len > 0 && line[0] == '#') {  // debug builds only (#page, #snap, ...)
    debug_command(line);
    return;
  }
  if (len == 0 || line[0] != '{') return;  // log noise or a blank line
  if (g_session.transport == Transport::Ws) {
    if (g_session.authed) {
      Serial.print(R"({"t":"error","code":"busy"})" "\n");
      return;
    }
    g_ws->close(g_session.client);
    g_session = Session{};
  }
  if (g_session.transport != Transport::Usb) {
    g_usb_bin.reset();
    start_session(Transport::Usb, 0);
  }
  BinChunk chunk;
  if (!serial_bin_parse(line, len, chunk)) {
    handle_text(line, len);
    return;
  }
  g_session.last_rx_ms = millis();
  if (!g_session.authed) {
    send_error("unauthorized");
    return;
  }
  BinAssembler::Result r = g_usb_bin.feed(chunk);
  if (r == BinAssembler::Result::Bad) {
    send_error("bad_message");
    return;
  }
  char ack[48];
  snprintf(ack, sizeof ack, R"({"t":"bin_ok","off":%lu})", static_cast<unsigned long>(g_usb_bin.next()));
  send_raw(ack);  // before the frame's own reply (e.g. ota_progress)
  if (r == BinAssembler::Result::Done) {
    handle_binary(g_usb_bin.data(), g_usb_bin.size());
    g_usb_bin.release();
  }
}

void poll_usb() {
  if (!g_line) {
    if (!Serial.available()) return;
    g_line = static_cast<char*>(malloc(kMaxText + 1));
    if (!g_line) return;
  }
  while (Serial.available()) {
    int c = Serial.read();
    if (c < 0) break;
    if (c == '\n' || c == '\r') {
      if (!g_line_overflow && g_line_len) {
        g_line[g_line_len] = 0;
        handle_usb_line(g_line, g_line_len);
      }
      g_line_len = 0;
      g_line_overflow = false;
    } else if (g_line_len < kMaxText) {
      g_line[g_line_len++] = static_cast<char>(c);
    } else {
      g_line_overflow = true;  // drop the whole line
    }
  }
}

}  // namespace

void companion_link_begin() {
  g_queue = xQueueCreate(8, sizeof(Event));
  g_fs_ok = LittleFS.begin(true, "/littlefs", 4, "littlefs");
  if (g_fs_ok) {
    LittleFS.mkdir("/art");
    LittleFS.mkdir("/icons");
  } else {
    log_w("littlefs mount failed; art and icons disabled");
  }
  g_server = new AsyncWebServer(kPort);
  g_ws = new AsyncWebSocket("/ws");
  g_ws->onEvent(on_ws_event);
  g_server->addHandler(g_ws);
  g_server->begin();
  publish_link();
}

void companion_link_loop() {
  Event ev;
  while (xQueueReceive(g_queue, &ev, 0) == pdTRUE) {
    handle_event(ev);
    free(ev.data);
  }
  g_image_client = g_session.transport == Transport::Ws && g_session.authed ? g_session.client : 0;
  poll_usb();

  uint32_t now = millis();
  if (g_pair.code && static_cast<int32_t>(now - g_pair.deadline_ms) >= 0) {
    clear_pairing();
    publish_link();
  }
  // Unauthenticated Wi-Fi sessions may sit idle (the person is reading the pairing
  // prompt); they give way to any newcomer and close with the TCP connection.
  bool watched = g_session.authed || g_session.transport == Transport::Usb;
  if (watched && !g_pair.code && now - g_session.last_rx_ms > kIdleTimeoutMs) {
    log_w("companion idle for %lus, dropping session", static_cast<unsigned long>(kIdleTimeoutMs / 1000));
    end_session();
  }
  static uint32_t last_state = 0;
  if (g_session.authed && now - last_state > 10000) {
    last_state = now;
    send_state();
  }
  if (g_ws) g_ws->cleanupClients(2);
  if (g_restart_at && static_cast<int32_t>(now - g_restart_at) >= 0) ESP.restart();
}

bool companion_send_cmd(const char* cmd, int32_t arg) {
  if (!g_session.authed) return false;
  char buf[96];
  if (!protocol_write_cmd(buf, sizeof buf, cmd, arg)) return false;
  send_raw(buf);
  return true;
}

const LinkState& companion_link_state() { return g_link; }

void companion_link_cancel_pairing() {
  clear_pairing();
  publish_link();
}

void companion_link_drop_session() { end_session(); }
