#pragma once
// The printer list (settings().printers) and the topic every printer's
// state change goes out on. Every call runs on the UI task.
#include <cstdint>

#include "printer_slot.h"

// Payload of Topic::Printer.
struct PrinterEvent {
  uint8_t slot;  // the printer whose state changed, or kAllPrinters
};
constexpr uint8_t kAllPrinters = 0xFF;  // the list itself changed: rebuild

const PrinterList& printers();
// Stores a new list from the PC app, reconnects what changed and publishes kAllPrinters.
void printers_set(const PrinterList& list);
void printers_publish(uint8_t slot);
// Printing / paused / failed, from whichever service owns the slot.
PrinterActivity printer_activity(int slot);
