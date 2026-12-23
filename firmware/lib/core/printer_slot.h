#pragma once
// The printers the PC app set up: at most kMaxPrinters, in the user's order.
// Klipper printers are driven straight from the board (Moonraker); Bambu
// printers are read-only status relayed by the PC app. OctoPrint is reserved.
#include <cstdint>

constexpr int kMaxPrinters = 6;

enum class PrinterKind : uint8_t { None = 0, Klipper = 1, Bambu = 2, OctoPrint = 3 };

struct PrinterSlot {
  PrinterKind kind;
  char name[24];
  char url[96];  // Klipper: Moonraker address
  char key[64];  // Klipper: Moonraker API key (optional)
};

struct PrinterList {
  uint8_t count;
  PrinterSlot slots[kMaxPrinters];
};

// "klipper" / "bambu" / "octoprint"; anything else is None.
PrinterKind printer_kind(const char* s);

// How much a printer needs attention, for ordering the Home card and picking
// the rail pill. Higher is more urgent to show.
enum class PrinterActivity : uint8_t { None = 0, Error = 1, Paused = 2, Printing = 3 };

struct PrinterState;
struct BambuState;
PrinterActivity klipper_activity(const PrinterState& p);  // an error counts only with a job loaded
PrinterActivity bambu_activity(const BambuState& b);      // Preparing counts as printing

// Fills out[] with slot indexes 0..n-1: active printers first, the rest after,
// each group in the user's order. Returns n.
int printers_by_relevance(const PrinterActivity* act, int n, uint8_t* out);
// The slot the rail pill follows: the first printing printer, else the first
// paused one, else the first in error with a job. -1 when none.
int printers_pill_slot(const PrinterActivity* act, int n);
