#include "services/moonraker.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WebSocketsClient.h>
#include <WiFi.h>
#include <lwip/sockets.h>

#include <algorithm>
#include <cstring>
#include <new>

#include "services/printers.h"
#include "services/settings.h"

namespace {

// Fields we subscribe to. exclude_object's object list (with polygons) can
// exceed the WebSocket library's 15 KB message limit, so names are fetched
// over HTTP with a streaming filter instead (fetch_objects).
constexpr const char* kSubscribe =
    R"({"objects":{"print_stats":["filename","print_duration","state","message","info"],)"
    R"("virtual_sdcard":["progress"],"display_status":["message"],"extruder":["temperature","target"],)"
    R"("heater_bed":["temperature","target"],"fan":["speed"],)"
    R"("gcode_move":["speed_factor","extrude_factor","homing_origin"],"toolhead":["homed_axes"],)"
    R"("idle_timeout":["state"],"exclude_object":["excluded_objects"],)"
    R"("filament_switch_sensor filament_sensor":["filament_detected"],"webhooks":["state","state_message"]}})";

constexpr uint32_t kCallTimeoutMs = 5000;
constexpr uint32_t kGcodeTimeoutMs = 120000;  // G28, M109 and friends reply when done
constexpr uint32_t kOfflineGraceMs = 3000;    // heartbeat finds a dead link in ≤ 6 s
constexpr uint32_t kResubscribeMs = 3000;
constexpr uint32_t kPingMs = 2000;
constexpr uint32_t kSilentMs = 6000;   // no frame (or pong) for this long: the link is dead
constexpr uint32_t kStuckMs = 2000;    // pings refused for this long: drop the link
constexpr int kMaxPending = 8;
constexpr size_t kMacroLen = 32;

// ---- task → UI ---------------------------------------------------------------

enum class Ev : uint8_t { Status, Offline, Banner, Files, Macros };
struct Event {
  Ev kind;
  uint8_t slot;
  uint32_t gen;  // the slot's printer when posted; the UI drops events from an older one
  void* data;    // malloc'd; freed on the UI side
  size_t count;
};

// ---- UI → task ---------------------------------------------------------------

// Calls and macro lists go out on their own task (g_calls), so an emergency stop
// never waits behind another printer's connect attempt or an HTTP download.
// File lists and object names are HTTP and block: they run on the socket task (g_fetches).
enum class Cmd : uint8_t { Call, Files, Macros, Objects };
struct Command {
  Cmd kind;
  uint8_t slot;
  uint32_t gen;  // the slot's printer when queued; dropped if the slot holds another one now
  char method[40];
  char* params;  // malloc'd JSON or nullptr
};

// One address per slot; an empty url means the slot isn't a Klipper printer.
struct Config {
  char url[kMaxPrinters][96];
  char key[kMaxPrinters][64];
  uint32_t gen[kMaxPrinters];
};

QueueHandle_t g_events = nullptr;
QueueHandle_t g_calls = nullptr;
QueueHandle_t g_fetches = nullptr;
// The newest config not yet applied, handed over by pointer: a ~1 KB queue item and
// its copy on the socket task would sit in the heap for good.
Config* g_cfg = nullptr;
portMUX_TYPE g_cfg_mux = portMUX_INITIALIZER_UNLOCKED;
volatile bool g_connected[kMaxPrinters] = {};
volatile bool g_resync[kMaxPrinters] = {};  // the UI couldn't read an update: fetch the whole state again

// ---- UI-side state -----------------------------------------------------------

struct UiSlot {
  KlipperState state;
  void (*files_cb)(const FileEntry*, size_t);
  void (*macros_cb)(const char* const*, size_t);
  char last_filename[sizeof(PrinterState::filename)];
  uint32_t gen;  // g_gen when this state was started
};
// Heap, and only for slots that are Klipper printers with an address: six
// static states (~9 KB) don't fit in the ESP32's static DRAM.
UiSlot* g_ui[kMaxPrinters] = {};
KlipperState g_blank{};  // what an unconfigured slot reads as
// Which printer each slot holds: bumps when the slot's address changes or it stops
// being a Klipper printer. Events and commands carry it, so nothing meant for the
// printer that used to be in a slot reaches the one there now.
uint32_t g_gen[kMaxPrinters] = {};
uint32_t g_url_hash[kMaxPrinters] = {};

uint32_t hash(const char* s) {
  uint32_t h = 2166136261u;  // FNV-1a
  for (; *s; ++s) h = (h ^ uint8_t(*s)) * 16777619u;
  return h;
}

char* dup(const char* s, size_t len) {
  char* p = static_cast<char*>(malloc(len + 1));
  if (!p) return nullptr;
  memcpy(p, s, len);
  p[len] = '\0';
  return p;
}

// ---- task side ---------------------------------------------------------------

enum class Pending : uint8_t { None, Subscribe, Call, Macros };
struct PendingCall {
  Pending kind = Pending::None;
  uint32_t id = 0;
  uint32_t deadline = 0;
  char method[40] = {};
};

// Two tasks touch a Conn: the socket task (connect, loop, subscribe, HTTP) and the
// call task (send). `lock` guards ws, pending and next_id; the socket task holds it
// while it services this one socket, never while it works on another.
// A blocked write hangs the board. WiFiClient::write retries a refused send for
// about 10 s, and the library's own write loop retries that again. All that time
// the socket task reads no socket, and their unread frames pin the Wi-Fi driver's
// RX buffers. ACKs stop getting in, so the send never clears. The whole network
// stack stalls, the companion link with it, until the socket closes. So this
// client never writes through the library once connected. Frames go out
// non-blocking (send_now), and a socket that keeps refusing them is closed
// without the close handshake. The library's loop() still reads; it only writes
// for the handshake and to answer pings, which Moonraker doesn't send.
class MrSocket : public WebSocketsClient {
 public:
  // false if nothing was sent: try again later. A frame half sent can't be
  // finished or taken back, so that drops the link.
  bool send_now(uint8_t opcode, const char* data, size_t len) {
    const int fd = _client.tcp ? _client.tcp->fd() : -1;
    if (fd < 0) return false;
    const size_t head = len < 126 ? 6 : len < 65536 ? 8 : 14;
    auto* buf = static_cast<uint8_t*>(malloc(head + len));
    if (!buf) return false;
    size_t i = 0;
    buf[i++] = 0x80 | opcode;  // FIN, one frame
    if (len < 126) {
      buf[i++] = 0x80 | len;  // masked, as every client frame must be
    } else if (len < 65536) {
      buf[i++] = 0x80 | 126;
      buf[i++] = len >> 8;
      buf[i++] = len & 0xFF;
    } else {
      buf[i++] = 0x80 | 127;
      for (int b = 7; b >= 0; --b) buf[i++] = b < 4 ? (uint64_t(len) >> (8 * b)) & 0xFF : 0;
    }
    const uint32_t mask = esp_random();
    memcpy(buf + i, &mask, 4);
    const uint8_t* m = buf + i;
    i += 4;
    for (size_t k = 0; k < len; ++k) buf[i + k] = uint8_t(data[k]) ^ m[k & 3];
    const int sent = send(fd, buf, head + len, MSG_DONTWAIT);
    free(buf);
    if (sent == int(head + len)) return true;
    if (sent > 0) drop();
    return false;
  }
  bool has_data() const { return _client.tcp && _client.tcp->available() > 0; }
  // The next loop() sees the socket gone and reports WStype_DISCONNECTED.
  void drop() {
    if (_client.tcp) _client.tcp->stop();
  }
};

struct Conn {
  SemaphoreHandle_t lock = nullptr;
  uint32_t gen = 0;  // written only by the socket task, under lock
  uint32_t next_id = 1;
  MrSocket* ws = nullptr;
  char url[96] = {};
  char key[64] = {};
  MoonrakerUrl addr{};
  bool have_url = false;
  PendingCall pending[kMaxPending];
  bool subscribed = false;
  uint32_t subscribe_at = 0;
  uint32_t down_since = 0;
  uint32_t last_rx = 0;
  uint32_t last_ping = 0;
  uint32_t stuck_since = 0;  // 0 while the socket can take a write
  bool offline_posted = false;
};
// Made the first time a slot gets a Klipper address and kept from then on, so the
// call task can't be left holding a freed one. Heap is tight: Wi-Fi needs ~1.6 KB
// blocks for every frame it receives, so six idle slots mustn't hold memory.
Conn* volatile g_conns[kMaxPrinters] = {};

bool post(uint8_t slot, Ev kind, void* data, size_t count) {
  Event ev{kind, slot, g_conns[slot] ? g_conns[slot]->gen : 0, data, count};
  if (xQueueSend(g_events, &ev, 0) == pdTRUE) return true;
  free(data);
  return false;
}

bool post_text(uint8_t slot, Ev kind, const char* s, size_t len) {
  char* p = dup(s, len);
  return p && post(slot, kind, p, len);
}

void post_text(uint8_t slot, Ev kind, const char* s) { post_text(slot, kind, s, strlen(s)); }

PendingCall* add_pending(Conn& c, Pending kind, const char* method, uint32_t timeout) {
  for (auto& p : c.pending) {
    if (p.kind == Pending::None) {
      p.kind = kind;
      p.id = c.next_id++;
      p.deadline = millis() + timeout;
      strlcpy(p.method, method, sizeof p.method);
      return &p;
    }
  }
  return nullptr;
}

// Caller holds c.lock.
bool send_rpc(Conn& c, Pending kind, const char* method, const char* params, uint32_t timeout) {
  if (!c.ws) return false;
  PendingCall* p = add_pending(c, kind, method, timeout);
  if (!p) return false;
  String msg;
  msg.reserve(64 + strlen(method) + (params ? strlen(params) : 0));
  msg += R"({"jsonrpc":"2.0","method":")";
  msg += method;
  msg += '"';
  if (params && *params) {
    msg += R"(,"params":)";
    msg += params;
  }
  msg += R"(,"id":)";
  msg += p->id;
  msg += '}';
  if (!c.ws->send_now(0x1, msg.c_str(), msg.length())) {
    p->kind = Pending::None;
    return false;
  }
  return true;
}

void subscribe(Conn& c) {
  c.subscribe_at = millis() + kResubscribeMs;  // retry unless the result arrives
  send_rpc(c, Pending::Subscribe, "printer.objects.subscribe", kSubscribe, kCallTimeoutMs);
}

void post_klippy_not_ready(uint8_t slot, const char* why) {
  char buf[192];
  JsonDocument d;
  d[0]["webhooks"]["state"] = "startup";
  d[0]["webhooks"]["state_message"] = why;
  d[1] = 0;
  size_t n = serializeJson(d, buf, sizeof buf);
  post_text(slot, Ev::Status, buf, n);
}

void banner(uint8_t slot, const char* method, const char* message) {
  char buf[96];
  snprintf(buf, sizeof buf, "%s", message && *message ? message : method);
  post_text(slot, Ev::Banner, buf);
}

// Text after `"key":` in a JSON-RPC message; ArduinoJson stops at the end of
// the first value, so the rest of the envelope doesn't matter.
const char* after_key(const char* msg, size_t len, const char* key, size_t& rest) {
  const char* p = static_cast<const char*>(memmem(msg, len, key, strlen(key)));
  if (!p) return nullptr;
  p += strlen(key);
  rest = len - size_t(p - msg);
  return p;
}

void handle_macros(uint8_t slot, const char* msg, size_t len) {
  JsonDocument filter;
  filter["result"]["objects"] = true;
  JsonDocument doc;
  if (deserializeJson(doc, msg, len, DeserializationOption::Filter(filter))) return;
  auto* names = static_cast<char(*)[kMacroLen]>(calloc(kMaxMacros, kMacroLen));
  if (!names) return;
  size_t n = 0;
  for (const char* o : doc["result"]["objects"].as<JsonArrayConst>()) {
    if (!o || strncmp(o, "gcode_macro ", 12) != 0) continue;
    const char* name = o + 12;
    if (*name == '_' || strlen(name) >= kMacroLen) continue;
    if (n >= kMaxMacros) break;
    strlcpy(names[n++], name, kMacroLen);
  }
  post(slot, Ev::Macros, names, n);
}

// The handlers below run inside a socket's loop() on the socket task, with its lock held.
void handle_response(uint8_t slot, const char* msg, size_t len) {
  Conn& c = *g_conns[slot];
  JsonDocument filter;
  filter["id"] = true;
  filter["error"]["message"] = true;
  JsonDocument doc;
  if (deserializeJson(doc, msg, len, DeserializationOption::Filter(filter))) return;
  uint32_t id = doc["id"] | 0u;
  PendingCall* call = nullptr;
  for (auto& p : c.pending)
    if (p.kind != Pending::None && p.id == id) call = &p;
  if (!call) return;
  const Pending kind = call->kind;
  call->kind = Pending::None;
  const char* err = doc["error"]["message"];
  const bool failed = !doc["error"].isNull();

  switch (kind) {
    case Pending::Subscribe:
      if (failed) {
        post_klippy_not_ready(slot, err ? err : "Klipper not ready");
        return;  // retried at subscribe_at
      } else {
        size_t rest;
        const char* r = after_key(msg, len, "\"result\":", rest);
        c.subscribed = !r || post_text(slot, Ev::Status, r, rest);  // lost: retried at subscribe_at
      }
      return;
    case Pending::Call:
      if (failed) banner(slot, call->method, err);
      return;
    case Pending::Macros:
      if (!failed) handle_macros(slot, msg, len);
      return;
    case Pending::None: return;
  }
}

void handle_text(uint8_t slot, const char* msg, size_t len) {
  Conn& c = *g_conns[slot];
  static const char kMethod[] = "\"method\":\"";
  size_t rest;
  if (const char* m = after_key(msg, len, kMethod, rest)) {
    if (rest >= 20 && !strncmp(m, "notify_status_update", 20)) {
      size_t prest;
      const char* p = after_key(msg, len, "\"params\":", prest);
      // Updates carry only what changed, so a lost one (no memory, full queue) would leave
      // the state wrong for good, and buttons refused: subscribe again for the whole state.
      if (p && !post_text(slot, Ev::Status, p, prest) && c.subscribed) {
        c.subscribed = false;
        c.subscribe_at = millis() + 1000;
      }
    } else if (rest >= 19 && !strncmp(m, "notify_klippy_ready", 19)) {
      subscribe(c);
    } else if (rest >= 26 && !strncmp(m, "notify_klippy_disconnected", 26)) {
      c.subscribed = false;
      post_klippy_not_ready(slot, "Klipper disconnected");
      c.subscribe_at = millis() + kResubscribeMs;
    } else if (rest >= 22 && !strncmp(m, "notify_klippy_shutdown", 22)) {
      // webhooks.state arrives through the subscription.
    }
    return;
  }
  if (memmem(msg, len, "\"id\":", 5)) handle_response(slot, msg, len);
}

// Runs inside the socket's own loop() or send, with its lock held.
void on_ws(uint8_t slot, WStype_t type, uint8_t* payload, size_t len) {
  Conn& c = *g_conns[slot];
  c.last_rx = millis();
  switch (type) {
    case WStype_CONNECTED:
      c.last_ping = c.last_rx;
      c.stuck_since = 0;
      g_connected[slot] = true;
      c.subscribed = false;
      c.offline_posted = false;
      subscribe(c);
      break;
    case WStype_DISCONNECTED:
      if (g_connected[slot]) c.down_since = millis();
      g_connected[slot] = false;
      c.subscribed = false;
      for (auto& p : c.pending) p.kind = Pending::None;
      break;
    case WStype_TEXT: handle_text(slot, reinterpret_cast<const char*>(payload), len); break;
    default: break;
  }
}

String base_url(const Conn& c) {
  String s = "http://";
  s += c.addr.host;
  s += ':';
  s += c.addr.port;
  return s;
}

// Socket task only, which is the only writer of url, key and addr: no lock needed to read them.
bool http_get(const Conn& c, HTTPClient& http, const String& path) {
  http.setTimeout(kCallTimeoutMs);
  http.useHTTP10(true);  // no chunked encoding: lets us stream-parse
  if (!http.begin(base_url(c) + path)) return false;
  if (c.key[0]) http.addHeader("X-Api-Key", c.key);
  if (http.GET() != 200) {
    http.end();
    return false;
  }
  return true;
}

void fetch_files(uint8_t slot) {
  HTTPClient http;
  if (!http_get(*g_conns[slot], http, "/server/files/list?root=gcodes")) {
    banner(slot, "files", "Couldn't load the file list");
    return;
  }
  // One entry at a time, keeping the newest: a long list held whole can exhaust the heap.
  auto* files = static_cast<FileEntry*>(calloc(kMaxFiles, sizeof(FileEntry)));
  JsonDocument filter;
  filter["path"] = true;
  filter["modified"] = true;
  Stream& in = http.getStream();
  in.setTimeout(kCallTimeoutMs);
  size_t n = 0;
  bool more = true;
  bool ok = files && in.find("\"result\"") && in.find("[");
  if (ok) {
    for (int i = 0; i < 100 && !in.available(); ++i) delay(10);
    if (in.peek() == ']') more = false;  // an empty list
  }
  while (ok && more) {
    JsonDocument f;
    if (deserializeJson(f, in, DeserializationOption::Filter(filter))) {
      ok = false;
      break;
    }
    const char* path = f["path"];
    if (path && strlen(path) < sizeof files[0].path) {  // can't start a cut-off path
      FileEntry entry{};
      strlcpy(entry.path, path, sizeof entry.path);
      entry.modified = uint32_t(f["modified"] | 0.0);
      if (n < kMaxFiles) {
        files[n++] = entry;
      } else {
        // Replace the oldest kept entry if this one is newer.
        auto oldest = std::min_element(files, files + n,
                                       [](const FileEntry& a, const FileEntry& b) { return a.modified < b.modified; });
        if (entry.modified > oldest->modified) *oldest = entry;
      }
    }
    more = in.findUntil(",", "]");
  }
  http.end();
  if (!ok) {
    free(files);
    banner(slot, "files", "Couldn't read the file list");
    return;
  }
  std::sort(files, files + n, [](const FileEntry& a, const FileEntry& b) { return a.modified > b.modified; });
  post(slot, Ev::Files, files, n);
}

void fetch_objects(uint8_t slot) {
  HTTPClient http;
  if (!http_get(*g_conns[slot], http, "/printer/objects/query?exclude_object=objects,excluded_objects")) return;
  JsonDocument filter;
  filter["result"]["status"]["exclude_object"]["objects"][0]["name"] = true;
  filter["result"]["status"]["exclude_object"]["excluded_objects"] = true;
  JsonDocument doc;
  DeserializationError e = deserializeJson(doc, http.getStream(), DeserializationOption::Filter(filter));
  http.end();
  if (e) return;
  String out;
  serializeJson(doc["result"], out);
  post_text(slot, Ev::Status, out.c_str(), out.length());
}

// Socket task, with c.lock held.
void apply_slot(uint8_t slot, const char* url, const char* key, uint32_t gen) {
  Conn& c = *g_conns[slot];
  c.gen = gen;
  if (!strcmp(c.url, url) && !strcmp(c.key, key)) return;  // unchanged: keep the link
  strlcpy(c.url, url, sizeof c.url);
  strlcpy(c.key, key, sizeof c.key);
  if (c.ws) c.ws->disconnect();
  g_connected[slot] = false;
  c.subscribed = false;
  for (auto& p : c.pending) p.kind = Pending::None;
  c.have_url = moonraker_parse_url(url, c.addr);
  c.down_since = millis();
  c.offline_posted = false;
  if (!c.have_url) {
    // Not a Klipper printer any more: give the socket's memory back.
    delete c.ws;
    c.ws = nullptr;
    return;
  }
  if (!c.ws) {
    c.ws = new MrSocket();
    c.ws->onEvent([slot](WStype_t type, uint8_t* payload, size_t len) { on_ws(slot, type, payload, len); });
  }
  if (key[0]) {
    char header[80];
    snprintf(header, sizeof header, "X-Api-Key: %s", key);
    c.ws->setExtraHeaders(header);
  } else {
    c.ws->setExtraHeaders(nullptr);
  }
  c.ws->begin(c.addr.host, c.addr.port, "/websocket");
  c.ws->setReconnectInterval(1000);
  // Our own heartbeat (service()): the library's would ping a full send buffer.
}

void apply_config(const Config& cfg) {
  for (uint8_t i = 0; i < kMaxPrinters; ++i) {
    if (!g_conns[i]) {
      if (!cfg.url[i][0]) continue;
      auto* fresh = new (std::nothrow) Conn();
      if (!fresh) continue;
      if (!(fresh->lock = xSemaphoreCreateMutex())) {
        delete fresh;
        continue;
      }
      g_conns[i] = fresh;
    }
    Conn& c = *g_conns[i];
    xSemaphoreTake(c.lock, portMAX_DELAY);
    apply_slot(i, cfg.url[i], cfg.key[i], cfg.gen[i]);
    xSemaphoreGive(c.lock);
  }
}

// Call task. Waits for the socket only while the socket task services that one
// socket; a connected socket's loop() is quick, and one that's down fails here first.
void run_call(const Command& cmd) {
  Conn* c = g_conns[cmd.slot];
  const bool gcode = cmd.kind == Cmd::Call && !strcmp(cmd.method, "printer.gcode.script");
  bool sent = false, stale = false;
  if (c && g_connected[cmd.slot] && xSemaphoreTake(c->lock, pdMS_TO_TICKS(1000)) == pdTRUE) {
    stale = cmd.gen != c->gen;  // the slot holds another printer now: never send it this
    if (!stale && c->have_url && g_connected[cmd.slot]) {
      sent = cmd.kind == Cmd::Call
                 ? send_rpc(*c, Pending::Call, cmd.method, cmd.params, gcode ? kGcodeTimeoutMs : kCallTimeoutMs)
                 : send_rpc(*c, Pending::Macros, "printer.objects.list", nullptr, kCallTimeoutMs);
    }
    xSemaphoreGive(c->lock);
  }
  if (!sent && !stale && cmd.kind == Cmd::Call) banner(cmd.slot, cmd.method, "Printer isn't connected");
}

void call_task(void*) {
  Command cmd;
  for (;;) {
    if (xQueueReceive(g_calls, &cmd, portMAX_DELAY) != pdTRUE) continue;
    if (cmd.slot < kMaxPrinters) run_call(cmd);
    free(cmd.params);
  }
}

// Socket task, with c.lock held.
void service(uint8_t slot, uint32_t now) {
  Conn& c = *g_conns[slot];
  if (!c.have_url) return;
  const bool up = g_connected[slot];
  if (WiFi.status() == WL_CONNECTED) {
    c.ws->loop();
    // loop() handles one frame; read what's queued so it doesn't pin RX buffers.
    for (int n = 0; n < 8 && g_connected[slot] && c.ws->has_data(); ++n) c.ws->loop();
    now = millis();  // the frames just read moved last_rx past the caller's time
    if (up && g_connected[slot]) {
      if (now - c.last_ping >= kPingMs) {
        if (c.ws->send_now(0x9, nullptr, 0)) {
          c.last_ping = now;
          c.stuck_since = 0;
        } else if (!c.stuck_since) {
          c.stuck_since = now | 1;
        }
      }
      if ((c.stuck_since && now - c.stuck_since >= kStuckMs) || now - c.last_rx >= kSilentMs) {
        log_w("printer %u link stalled, reconnecting", slot);
        c.stuck_since = 0;
        c.ws->drop();
      }
    }
    if (g_resync[slot] && c.subscribed) {
      g_resync[slot] = false;
      c.subscribed = false;
      c.subscribe_at = now + 1000;
    }
    if (!up) {
      // Back off 1 → 30 s: half the time we've been down.
      uint32_t down = now - c.down_since;
      c.ws->setReconnectInterval(std::min<uint32_t>(30000, std::max<uint32_t>(1000, down / 2)));
    } else if (!c.subscribed && int32_t(now - c.subscribe_at) >= 0) {
      subscribe(c);
    }
    for (auto& p : c.pending) {
      if (p.kind != Pending::None && int32_t(now - p.deadline) >= 0) {
        if (p.kind == Pending::Call) banner(slot, p.method, "Printer didn't respond");
        p.kind = Pending::None;
      }
    }
  }
  if (!g_connected[slot] && !c.offline_posted && millis() - c.down_since > kOfflineGraceMs) {
    c.offline_posted = true;
    post(slot, Ev::Offline, nullptr, 0);
  }
}

void socket_task(void*) {
  for (;;) {
    portENTER_CRITICAL(&g_cfg_mux);
    Config* cfg = g_cfg;
    g_cfg = nullptr;
    portEXIT_CRITICAL(&g_cfg_mux);
    if (cfg) {
      apply_config(*cfg);
      free(cfg);
    }

    for (uint8_t i = 0; i < kMaxPrinters; ++i) {
      if (!g_conns[i]) continue;
      Conn& c = *g_conns[i];
      xSemaphoreTake(c.lock, portMAX_DELAY);
      service(i, millis());
      xSemaphoreGive(c.lock);
    }

    Command cmd;
    while (xQueueReceive(g_fetches, &cmd, 0) == pdTRUE) {
      // gen is written only on this task, so it can be read without the lock.
      const Conn* c = cmd.slot < kMaxPrinters ? g_conns[cmd.slot] : nullptr;
      if (c && c->have_url && cmd.gen == c->gen) {
        if (cmd.kind == Cmd::Files) fetch_files(cmd.slot);
        else fetch_objects(cmd.slot);
      }
      free(cmd.params);
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

bool queue_cmd(int slot, Cmd kind, const char* method, const char* params) {
  if (!g_calls || slot < 0 || slot >= kMaxPrinters) return false;
  Command c{kind, static_cast<uint8_t>(slot), g_gen[slot], {}, nullptr};
  if (method) strlcpy(c.method, method, sizeof c.method);
  if (params && !(c.params = dup(params, strlen(params)))) return false;
  QueueHandle_t q = kind == Cmd::Call || kind == Cmd::Macros ? g_calls : g_fetches;
  if (xQueueSend(q, &c, 0) != pdTRUE) {
    free(c.params);
    return false;
  }
  return true;
}

}  // namespace

void moonraker_begin() {
  moonraker_reset(g_blank.printer);
  g_events = xQueueCreate(16, sizeof(Event));
  g_calls = xQueueCreate(8, sizeof(Command));
  g_fetches = xQueueCreate(4, sizeof(Command));
  xTaskCreatePinnedToCore(socket_task, "moonraker", 6656, nullptr, 1, nullptr, 0);
  // Above the socket task, so a queued call goes out as soon as its socket is free.
  // Under 1 KB of stack is used: a send is a few small buffers.
  xTaskCreatePinnedToCore(call_task, "moonraker_call", 2560, nullptr, 2, nullptr, 0);
  moonraker_reconfigure();
}

void moonraker_reconfigure() {
  auto* c = static_cast<Config*>(calloc(1, sizeof(Config)));  // ~1 KB: off the UI task's stack
  if (!c) return;
  const PrinterList& list = settings().printers;
  for (int i = 0; i < kMaxPrinters; ++i) {
    const bool klipper = i < list.count && list.slots[i].kind == PrinterKind::Klipper;
    if (klipper) {
      strlcpy(c->url[i], list.slots[i].url, sizeof c->url[i]);
      strlcpy(c->key[i], list.slots[i].key, sizeof c->key[i]);
    }
    // Another printer (or none) in this slot: a new generation, so anything still
    // queued for the old one is dropped on both sides.
    const uint32_t h = c->url[i][0] ? hash(c->url[i]) : 0;
    if (h != g_url_hash[i] || g_gen[i] == 0) {
      g_url_hash[i] = h;
      g_gen[i]++;
    }
    c->gen[i] = g_gen[i];
    if (!klipper || !c->url[i][0]) {
      free(g_ui[i]);
      g_ui[i] = nullptr;
      continue;
    }
    // A slot that now holds another printer starts from a blank state.
    if (g_ui[i] && (strcmp(c->url[i], g_ui[i]->state.url) != 0 || g_ui[i]->gen != g_gen[i])) {
      free(g_ui[i]);
      g_ui[i] = nullptr;
    }
    if (!g_ui[i]) {
      g_ui[i] = static_cast<UiSlot*>(calloc(1, sizeof(UiSlot)));
      if (!g_ui[i]) continue;  // shows as not set up
      moonraker_reset(g_ui[i]->state.printer);
      strlcpy(g_ui[i]->state.url, c->url[i], sizeof g_ui[i]->state.url);
      g_ui[i]->state.configured = true;
      g_ui[i]->gen = g_gen[i];
    }
  }
  portENTER_CRITICAL(&g_cfg_mux);
  Config* old = g_cfg;
  g_cfg = c;
  portEXIT_CRITICAL(&g_cfg_mux);
  free(old);
}

void moonraker_loop() {
  Event ev;
  bool changed[kMaxPrinters] = {};
  while (xQueueReceive(g_events, &ev, 0) == pdTRUE) {
    // No longer a Klipper printer, or posted for the printer that used to be in this slot.
    if (ev.slot >= kMaxPrinters || !g_ui[ev.slot] || ev.gen != g_ui[ev.slot]->gen) {
      free(ev.data);
      continue;
    }
    UiSlot& u = *g_ui[ev.slot];
    KlipperState& st = u.state;
    switch (ev.kind) {
      case Ev::Status:
        if (st.configured) {
          if (!moonraker_merge(st.printer, static_cast<const char*>(ev.data), ev.count)) g_resync[ev.slot] = true;
          changed[ev.slot] = true;
        }
        break;
      case Ev::Offline:
        if (st.configured) {
          st.printer.phase = PrintPhase::Offline;
          st.printer.klippy = 0;
          changed[ev.slot] = true;
        }
        break;
      case Ev::Banner:
        strlcpy(st.banner, static_cast<const char*>(ev.data), sizeof st.banner);
        st.banner_seq++;
        changed[ev.slot] = true;
        break;
      case Ev::Files:
        if (u.files_cb) u.files_cb(static_cast<const FileEntry*>(ev.data), ev.count);
        u.files_cb = nullptr;
        break;
      case Ev::Macros: {
        auto* names = static_cast<char(*)[kMacroLen]>(ev.data);
        const char* ptrs[kMaxMacros];
        for (size_t i = 0; i < ev.count; i++) ptrs[i] = names[i];
        if (u.macros_cb) u.macros_cb(ptrs, ev.count);
        u.macros_cb = nullptr;
        break;
      }
    }
    free(ev.data);
  }
  for (int i = 0; i < kMaxPrinters; ++i) {
    if (!changed[i] || !g_ui[i]) continue;
    UiSlot& u = *g_ui[i];
    PrinterState& p = u.state.printer;
    // A new file means new objects: fetch their names (not subscribed, see kSubscribe).
    if (strcmp(u.last_filename, p.filename) != 0) {
      strlcpy(u.last_filename, p.filename, sizeof u.last_filename);
      if (u.last_filename[0]) queue_cmd(i, Cmd::Objects, nullptr, nullptr);
      else p.object_count = 0, p.excluded_mask = 0;
    }
#ifdef DB_MOONRAKER_LOG
    static uint32_t last_log = 0;
    if (millis() - last_log > 5000) {
      last_log = millis();
      log_w("klipper[%d] phase=%d nozzle=%.1f/%.0f bed=%.1f/%.0f progress=%.3f eta=%ld objects=%u msg='%s'", i,
            int(p.phase), p.nozzle, p.nozzle_target, p.bed, p.bed_target, p.progress, long(p.eta_s), p.object_count,
            p.message);
    }
#endif
    printers_publish(i);
  }
}

uint32_t moonraker_generation(int slot) { return slot >= 0 && slot < kMaxPrinters ? g_gen[slot] : 0; }

const KlipperState& moonraker_state(int slot) {
  if (slot < 0 || slot >= kMaxPrinters || !g_ui[slot]) return g_blank;
  return g_ui[slot]->state;
}

#ifdef DB_DEBUG_TOOLS
void moonraker_debug_set(int slot, const PrinterState& p) {
  if (slot < 0 || slot >= kMaxPrinters) return;
  if (!g_ui[slot] && !(g_ui[slot] = static_cast<UiSlot*>(calloc(1, sizeof(UiSlot))))) return;
  g_ui[slot]->state.configured = true;
  g_ui[slot]->state.printer = p;
  printers_publish(slot);
}
#endif

bool moonraker_call(int slot, const char* method, const char* params_json) {
  if (slot < 0 || slot >= kMaxPrinters || !g_connected[slot]) return false;
  return queue_cmd(slot, Cmd::Call, method, params_json);
}

bool moonraker_gcode(int slot, const char* script) {
  JsonDocument d;
  d["script"] = script;
  String params;
  serializeJson(d, params);
  return moonraker_call(slot, "printer.gcode.script", params.c_str());
}

void moonraker_list_files(int slot, void (*cb)(const FileEntry*, size_t)) {
  if (slot < 0 || slot >= kMaxPrinters || !g_ui[slot]) return;
  g_ui[slot]->files_cb = cb;
  if (!queue_cmd(slot, Cmd::Files, nullptr, nullptr)) g_ui[slot]->files_cb = nullptr;
}

void moonraker_list_macros(int slot, void (*cb)(const char* const*, size_t)) {
  if (slot < 0 || slot >= kMaxPrinters || !g_ui[slot]) return;
  g_ui[slot]->macros_cb = cb;
  if (!queue_cmd(slot, Cmd::Macros, nullptr, nullptr)) g_ui[slot]->macros_cb = nullptr;
}

void moonraker_drop_callbacks() {
  for (UiSlot* u : g_ui)
    if (u) u->files_cb = nullptr, u->macros_cb = nullptr;
}
