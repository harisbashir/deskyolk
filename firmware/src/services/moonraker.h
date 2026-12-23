#pragma once
// Moonraker client for every Klipper printer in the list (WebSocket JSON-RPC,
// one socket per printer). The sockets run on one task and calls go out on
// another, so a printer that's off never delays a call to one that's on. State is merged and
// published on Topic::Printer from moonraker_loop(), which runs on the UI task
// like everything that publishes. Slots are indexes into settings().printers.
#include <cstddef>
#include <cstdint>

#include "moonraker_model.h"

struct KlipperState {
  PrinterState printer;
  bool configured;       // the slot is a Klipper printer with an address
  char url[96];          // the address this state belongs to
  uint32_t banner_seq;   // bumps when a new error banner should show
  char banner[96];       // Klipper's / Moonraker's error text
};

struct FileEntry {
  char path[96];
  uint32_t modified;
  uint32_t est_time_s;  // 0 unknown
};

constexpr size_t kMaxFiles = 40;
constexpr size_t kMaxMacros = 32;

void moonraker_begin();
void moonraker_loop();
// Call after settings().printers changed. Unchanged addresses keep their link.
void moonraker_reconfigure();
const KlipperState& moonraker_state(int slot);
// Changes whenever the slot starts holding a different printer (another address,
// or no Klipper printer). Calls carry the value they were made with and are dropped
// if it no longer matches, so a call is never sent to a printer it wasn't meant for.
uint32_t moonraker_generation(int slot);

// Queue a JSON-RPC call; false if not connected or the queue is full. Errors
// and timeouts (5 s; gcode scripts 120 s) appear as the slot's banner.
bool moonraker_call(int slot, const char* method, const char* params_json);
bool moonraker_gcode(int slot, const char* script);
// Newest first, at most kMaxFiles. The callback runs on the UI task.
void moonraker_list_files(int slot, void (*cb)(const FileEntry*, size_t));
// gcode_macro names without the prefix; hidden ones (leading "_") left out.
void moonraker_list_macros(int slot, void (*cb)(const char* const*, size_t));
// Forget every waiting files/macros callback (the control view switched printer).
void moonraker_drop_callbacks();

#ifdef DB_DEBUG_TOOLS
// Screenshot demo: show this state for a slot without a connection.
void moonraker_debug_set(int slot, const PrinterState& p);
#endif
