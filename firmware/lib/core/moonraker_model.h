#pragma once
// Printer state from Moonraker status objects. Host-testable: no Arduino.
#include <cstddef>
#include <cstdint>

enum class PrintPhase : uint8_t { Offline, Startup, Error, Standby, Printing, Paused, Complete, Cancelled };

constexpr int kMaxObjects = 16;

struct PrinterState {
  PrintPhase phase;
  char message[96];
  char filename[64];
  float progress;
  int32_t elapsed_s, eta_s;  // -1 unknown
  int layer, layer_total;    // 0 unknown
  float nozzle, nozzle_target, bed, bed_target;
  float fan;  // 0..1
  int speed_pct, flow_pct;
  float z_offset;
  bool homed_x, homed_y, homed_z;
  bool filament_present;
  bool busy;  // idle_timeout "Printing"
  uint8_t object_count;
  char objects[kMaxObjects][64];  // full names: EXCLUDE_OBJECT needs them
  uint16_t excluded_mask;
  // Raw states the phase is derived from; partial updates change one of them.
  uint8_t klippy;       // 0 unknown, 1 ready, 2 startup, 3 error/shutdown
  uint8_t print_state;  // 0 unknown, else PrintPhase of print_stats.state
};

// Clears everything; phase Offline, ETA unknown.
void moonraker_reset(PrinterState& st);
// Merges a printer.objects.subscribe/query result ({"status":{...}}), the
// params of notify_status_update ([{...}, eventtime]) or a bare status
// object. Only fields present change. Malformed input is ignored.
// False if the JSON couldn't be read (cut off, or no memory): nothing was merged.
bool moonraker_merge(PrinterState& st, const char* json, size_t len);

// "http://host:port[/...]", "ws://...", or a bare "host[:port]". No port means
// 7125 for a bare host and 80 when a scheme is given (a reverse proxy).
// https/wss are not supported.
struct MoonrakerUrl {
  char host[64];
  uint16_t port;
};
bool moonraker_parse_url(const char* url, MoonrakerUrl& out);
