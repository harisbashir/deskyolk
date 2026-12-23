#include "services/printers.h"

#include <cstring>

#include "bus.h"
#include "services/bambu.h"
#include "services/moonraker.h"
#include "services/settings.h"

const PrinterList& printers() { return settings().printers; }

void printers_set(const PrinterList& list) {
  PrinterList& cur = settings().printers;
  if (memcmp(&cur, &list, sizeof list) == 0) return;  // sent again on every session start
  cur = list;
  for (int i = cur.count; i < kMaxPrinters; ++i) memset(&cur.slots[i], 0, sizeof cur.slots[i]);
  settings_save();
  moonraker_reconfigure();
  bambu_reconfigure();
  printers_publish(kAllPrinters);
}

void printers_publish(uint8_t slot) {
  const PrinterEvent ev{slot};
  bus_publish(Topic::Printer, &ev);
}

PrinterActivity printer_activity(int slot) {
  const PrinterList& l = printers();
  if (slot < 0 || slot >= l.count) return PrinterActivity::None;
  switch (l.slots[slot].kind) {
    case PrinterKind::Klipper: return klipper_activity(moonraker_state(slot).printer);
    case PrinterKind::Bambu: return bambu_activity(bambu_state(slot));
    default: return PrinterActivity::None;
  }
}
