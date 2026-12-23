#include "printer_slot.h"

#include <cstring>
#include <initializer_list>

#include "bambu_model.h"
#include "moonraker_model.h"

PrinterKind printer_kind(const char* s) {
  if (!s) return PrinterKind::None;
  if (!strcmp(s, "klipper")) return PrinterKind::Klipper;
  if (!strcmp(s, "bambu")) return PrinterKind::Bambu;
  if (!strcmp(s, "octoprint")) return PrinterKind::OctoPrint;
  return PrinterKind::None;
}

int printers_by_relevance(const PrinterActivity* act, int n, uint8_t* out) {
  int k = 0;
  for (int i = 0; i < n; ++i)
    if (act[i] != PrinterActivity::None) out[k++] = static_cast<uint8_t>(i);
  for (int i = 0; i < n; ++i)
    if (act[i] == PrinterActivity::None) out[k++] = static_cast<uint8_t>(i);
  return n;
}

int printers_pill_slot(const PrinterActivity* act, int n) {
  for (PrinterActivity want : {PrinterActivity::Printing, PrinterActivity::Paused, PrinterActivity::Error})
    for (int i = 0; i < n; ++i)
      if (act[i] == want) return i;
  return -1;
}

PrinterActivity klipper_activity(const PrinterState& p) {
  switch (p.phase) {
    case PrintPhase::Printing: return PrinterActivity::Printing;
    case PrintPhase::Paused: return PrinterActivity::Paused;
    case PrintPhase::Error: return p.filename[0] ? PrinterActivity::Error : PrinterActivity::None;
    default: return PrinterActivity::None;
  }
}

PrinterActivity bambu_activity(const BambuState& b) {
  if (b.token_expired) return PrinterActivity::None;
  switch (b.phase) {
    case BambuPhase::Printing:
    case BambuPhase::Preparing: return PrinterActivity::Printing;
    case BambuPhase::Paused: return PrinterActivity::Paused;
    case BambuPhase::Failed: return PrinterActivity::Error;
    default: return PrinterActivity::None;
  }
}
