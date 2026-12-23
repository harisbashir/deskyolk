#include "services/bambu.h"

#include <cstring>

#include "services/printers.h"

namespace {
BambuState g_state[kMaxPrinters];
char g_name[kMaxPrinters][sizeof(PrinterSlot::name)];  // which printer each state belongs to
bool g_init = false;

void init() {
  if (g_init) return;
  g_init = true;
  for (auto& s : g_state) bambu_reset(s);
}

bool is_bambu(int slot) {
  const PrinterList& l = printers();
  return slot >= 0 && slot < l.count && l.slots[slot].kind == PrinterKind::Bambu;
}
}  // namespace

void bambu_set(int slot, const BambuState& st) {
  init();
  if (slot < 0) {
    for (int i = 0; i < printers().count && slot < 0; ++i)
      if (is_bambu(i)) slot = i;
  }
  if (!is_bambu(slot)) return;
  g_state[slot] = st;
  printers_publish(static_cast<uint8_t>(slot));
}

void bambu_link_lost() {
  init();
  for (int i = 0; i < kMaxPrinters; ++i) {
    BambuState& s = g_state[i];
    if (s.phase == BambuPhase::NotSetUp || s.phase == BambuPhase::Offline) continue;
    bambu_reset(s);
    s.phase = BambuPhase::Offline;
    if (is_bambu(i)) printers_publish(static_cast<uint8_t>(i));
  }
}

void bambu_reconfigure() {
  init();
  const PrinterList& l = printers();
  for (int i = 0; i < kMaxPrinters; ++i) {
    const char* name = is_bambu(i) ? l.slots[i].name : "";
    if (is_bambu(i) && strcmp(g_name[i], name) == 0) continue;
    bambu_reset(g_state[i]);  // the PC app sends the new printer's status right after the list
    strncpy(g_name[i], name, sizeof g_name[i] - 1);
  }
}

const BambuState& bambu_state(int slot) {
  init();
  return g_state[slot >= 0 && slot < kMaxPrinters ? slot : 0];
}
