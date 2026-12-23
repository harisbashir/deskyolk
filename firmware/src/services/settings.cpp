#include "services/settings.h"

#include <Preferences.h>

#include <cstring>

#include "protocol.h"

namespace {
Settings g_settings;
constexpr const char* kNs = "db";
constexpr uint8_t kPrintersVersion = 1;  // first byte of the "printers" blob

struct PrintersBlob {
  uint8_t version;
  PrinterList list;
};

void get_str(Preferences& p, const char* key, char* out, size_t cap) {
  out[0] = 0;
  if (p.isKey(key)) p.getString(key, out, cap);
  out[cap - 1] = 0;
}
}  // namespace

Settings& settings() { return g_settings; }

void settings_load() {
  memset(&g_settings, 0, sizeof(g_settings));
  g_settings.brightness = 200;
  g_settings.idle_dim_s = 300;
  g_settings.h24 = true;
  Preferences p;
  if (!p.begin(kNs, false)) return;  // read-write so the namespace exists
  PrintersBlob blob{};
  if (p.isKey("printers") && p.getBytesLength("printers") == sizeof blob) {
    p.getBytes("printers", &blob, sizeof blob);
    if (blob.version == kPrintersVersion && blob.list.count <= kMaxPrinters) g_settings.printers = blob.list;
  } else if (p.isKey("mr_url")) {
    // 0.3.x kept one Moonraker address: it becomes the first printer.
    char url[96], key[64];
    get_str(p, "mr_url", url, sizeof url);
    get_str(p, "mr_key", key, sizeof key);
    protocol_legacy_printers(url, key, g_settings.printers);
    blob = {kPrintersVersion, g_settings.printers};
    p.putBytes("printers", &blob, sizeof blob);
  }
  for (PrinterSlot& s : g_settings.printers.slots) {
    s.name[sizeof s.name - 1] = s.url[sizeof s.url - 1] = s.key[sizeof s.key - 1] = 0;
  }
  if (p.isKey("pair_key") && p.getBytesLength("pair_key") == sizeof(g_settings.pair_key)) {
    p.getBytes("pair_key", g_settings.pair_key, sizeof(g_settings.pair_key));
  }
  g_settings.paired = p.getBool("paired", false);
  g_settings.brightness = p.getUChar("bright", g_settings.brightness);
  g_settings.idle_dim_s = p.getUShort("idle_dim", g_settings.idle_dim_s);
  g_settings.utc_offset_s = p.getInt("utc_off", 0);
  g_settings.h24 = p.getBool("h24", true);
  if (p.isKey("wol_mac") && p.getBytesLength("wol_mac") == sizeof(g_settings.wol_mac)) {
    p.getBytes("wol_mac", g_settings.wol_mac, sizeof(g_settings.wol_mac));
    g_settings.has_wol_mac = true;
  }
  // 0.1.0 kept a Bambu cloud token here (the PC app holds it now); 0.3.x the single printer.
  for (const char* k : {"bb_token", "bb_uid", "bb_serial", "bb_region", "mr_url", "mr_key"}) {
    if (p.isKey(k)) p.remove(k);
  }
  p.end();
}

void settings_save() {
  Preferences p;
  if (!p.begin(kNs, false)) return;
  const PrintersBlob blob{kPrintersVersion, g_settings.printers};
  p.putBytes("printers", &blob, sizeof blob);
  p.putBytes("pair_key", g_settings.pair_key, sizeof(g_settings.pair_key));
  p.putBool("paired", g_settings.paired);
  p.putUChar("bright", g_settings.brightness);
  p.putUShort("idle_dim", g_settings.idle_dim_s);
  p.putInt("utc_off", g_settings.utc_offset_s);
  p.putBool("h24", g_settings.h24);
  if (g_settings.has_wol_mac) p.putBytes("wol_mac", g_settings.wol_mac, sizeof(g_settings.wol_mac));
  p.end();
}
