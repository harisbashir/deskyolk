#pragma once
// Which Klipper commands are allowed in a given printer state. Pages check the
// newest state at send time, not the state the screen was drawn from.
// Reasons are user-facing copy.
#include "moonraker_model.h"

struct Verdict {
  bool ok;
  const char* reason;  // nullptr when ok
};

Verdict canCommand(const PrinterState& st);  // Klipper ready (temps, fan, macros)
Verdict canJog(const PrinterState& st);      // also homing and motors off
Verdict canExtrude(const PrinterState& st);
Verdict canStartPrint(const PrinterState& st);
Verdict canCancel(const PrinterState& st);
Verdict canPause(const PrinterState& st);  // pause or resume

// Macros the Macros tab hides: a leading "_" or a print-flow macro.
bool isInternalMacro(const char* name);
