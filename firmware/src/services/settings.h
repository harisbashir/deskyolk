#pragma once
#include <cstdint>

#include "printer_slot.h"

// Everything configurable lives here; nothing personal is compiled in.
struct Settings {
  PrinterList printers;  // from the PC app
  uint8_t pair_key[32];
  bool paired;
  uint8_t brightness;
  uint16_t idle_dim_s;
  int32_t utc_offset_s;  // last offset the PC sent; used with SNTP when the PC is away
  bool h24;              // the PC's clock style
  bool has_wol_mac;
  uint8_t wol_mac[6];    // the PC's MAC, for Wake-on-LAN
};

Settings& settings();
void settings_load();   // NVS namespace "db"; missing keys get defaults
void settings_save();
