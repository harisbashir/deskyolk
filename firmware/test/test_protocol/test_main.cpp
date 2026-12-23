#include <unity.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "pairing.h"
#include "protocol.h"

namespace {
ParsedMsg g_msg;

MsgType parse(const char* json) { return protocol_parse(json, strlen(json), g_msg); }

bool valid_utf8(const char* s) {
  const unsigned char* p = reinterpret_cast<const unsigned char*>(s);
  while (*p) {
    int extra = 0;
    if (*p < 0x80) extra = 0;
    else if ((*p & 0xE0) == 0xC0) extra = 1;
    else if ((*p & 0xF0) == 0xE0) extra = 2;
    else if ((*p & 0xF8) == 0xF0) extra = 3;
    else return false;
    ++p;
    for (int i = 0; i < extra; ++i, ++p)
      if ((*p & 0xC0) != 0x80) return false;
  }
  return true;
}

uint32_t rng_zero() { return 0; }
uint32_t rng_max() { return 0xFFFFFFFFu; }
}  // namespace

void setUp() { memset(&g_msg, 0, sizeof(g_msg)); }
void tearDown() {}

void test_parse_stats_full() {
  TEST_ASSERT_EQUAL(MsgType::Stats,
                    parse(R"({"t":"stats","cpu_load":12.5,"cpu_temp":54,"gpu_load":30,"gpu_temp":61,)"
                          R"("gpu_name":"RTX 4070","ram_used_mb":12000,"ram_total_mb":32768,)"
                          R"("vram_used_mb":2048,"vram_total_mb":12288})"));
  const PcStats& s = g_msg.stats;
  TEST_ASSERT_EQUAL_FLOAT(12.5f, s.cpu_load);
  TEST_ASSERT_EQUAL_FLOAT(54.0f, s.cpu_temp);
  TEST_ASSERT_EQUAL_FLOAT(30.0f, s.gpu_load);
  TEST_ASSERT_EQUAL_FLOAT(61.0f, s.gpu_temp);
  TEST_ASSERT_EQUAL_STRING("RTX 4070", s.gpu_name);
  TEST_ASSERT_EQUAL_UINT32(12000, s.ram_used_mb);
  TEST_ASSERT_EQUAL_UINT32(32768, s.ram_total_mb);
  TEST_ASSERT_EQUAL_UINT32(2048, s.vram_used_mb);
  TEST_ASSERT_EQUAL_UINT32(12288, s.vram_total_mb);
}

void test_parse_stats_missing_cpu_temp_is_nan() {
  TEST_ASSERT_EQUAL(MsgType::Stats, parse(R"({"t":"stats","cpu_load":5,"cpu_temp":null})"));
  TEST_ASSERT_TRUE(std::isnan(g_msg.stats.cpu_temp));
  TEST_ASSERT_TRUE(std::isnan(g_msg.stats.gpu_temp));
  TEST_ASSERT_EQUAL_FLOAT(5.0f, g_msg.stats.cpu_load);
}

void test_parse_stats_fans() {
  TEST_ASSERT_EQUAL(MsgType::Stats, parse(R"({"t":"stats","cpu_load":5,"cpu_fan_rpm":1250,"gpu_fan_rpm":0})"));
  TEST_ASSERT_EQUAL_FLOAT(1250.0f, g_msg.stats.cpu_fan_rpm);
  TEST_ASSERT_EQUAL_FLOAT(0.0f, g_msg.stats.gpu_fan_rpm);  // zero-RPM mode, not unknown
}

void test_parse_stats_missing_fans_are_nan() {
  TEST_ASSERT_EQUAL(MsgType::Stats, parse(R"({"t":"stats","cpu_load":5})"));
  TEST_ASSERT_TRUE(std::isnan(g_msg.stats.cpu_fan_rpm));
  TEST_ASSERT_TRUE(std::isnan(g_msg.stats.gpu_fan_rpm));
}

void test_parse_media_truncates_long_title_utf8_safe() {
  std::string title;
  for (int i = 0; i < 200; ++i) title += "\xC3\xA9";  // é
  std::string json = R"({"t":"media","title":")" + title +
                     R"(","artist":"A","app":"Spotify","playing":true,"position":63,"duration":215,"volume":40,"art_id":7})";
  TEST_ASSERT_EQUAL(MsgType::Media, protocol_parse(json.c_str(), json.size(), g_msg));
  const Media& m = g_msg.media;
  TEST_ASSERT_LESS_OR_EQUAL(95, strlen(m.title));
  TEST_ASSERT_GREATER_THAN(90, strlen(m.title));
  TEST_ASSERT_TRUE(valid_utf8(m.title));
  TEST_ASSERT_EQUAL_STRING("Spotify", m.app);
  TEST_ASSERT_TRUE(m.playing);
  TEST_ASSERT_EQUAL_INT32(63, m.position_s);
  TEST_ASSERT_EQUAL_INT32(215, m.duration_s);
  TEST_ASSERT_EQUAL_UINT8(40, m.volume);
  TEST_ASSERT_EQUAL_UINT32(7, m.art_id);
}

void test_parse_media_missing_position_is_unknown() {
  TEST_ASSERT_EQUAL(MsgType::Media, parse(R"({"t":"media","title":"x","playing":false})"));
  TEST_ASSERT_EQUAL_INT32(-1, g_msg.media.position_s);
  TEST_ASSERT_EQUAL_INT32(-1, g_msg.media.duration_s);
}

void test_parse_unknown_type() {
  TEST_ASSERT_EQUAL(MsgType::Unknown, parse(R"({"t":"teleport","x":1})"));
  TEST_ASSERT_EQUAL(MsgType::Unknown, parse(R"({"x":1})"));
  TEST_ASSERT_EQUAL(MsgType::Unknown, parse(R"({"t":5})"));
}

void test_parse_malformed_json_returns_unknown_no_crash() {
  TEST_ASSERT_EQUAL(MsgType::Unknown, parse(R"({"t":"stats","cpu_load":)"));
  TEST_ASSERT_EQUAL(MsgType::Unknown, parse(""));
  TEST_ASSERT_EQUAL(MsgType::Unknown, parse("[1,2,3]"));
  TEST_ASSERT_EQUAL(MsgType::Unknown, protocol_parse(nullptr, 0, g_msg));
}

void test_parse_newer_hello_flagged() {
  TEST_ASSERT_EQUAL(MsgType::Hello, parse(R"({"t":"hello","v":2,"client":"DeskYolk Windows"})"));
  TEST_ASSERT_TRUE(g_msg.hello.newer);
  TEST_ASSERT_EQUAL_UINT32(2, g_msg.hello.v);
  TEST_ASSERT_EQUAL_STRING("DeskYolk Windows", g_msg.hello.client);
  TEST_ASSERT_EQUAL(MsgType::Hello, parse(R"({"t":"hello","v":1})"));
  TEST_ASSERT_FALSE(g_msg.hello.newer);
}

void test_parse_auth_and_pair_confirm() {
  TEST_ASSERT_EQUAL(MsgType::Auth, parse(R"({"t":"auth","mac":"abcd"})"));
  TEST_ASSERT_EQUAL_STRING("abcd", g_msg.auth.mac);
  TEST_ASSERT_EQUAL(MsgType::PairRequest, parse(R"({"t":"pair_request","client":"PC"})"));
  TEST_ASSERT_EQUAL(MsgType::PairConfirm, parse(R"({"t":"pair_confirm","nonce":"0011","mac":"ff"})"));
  TEST_ASSERT_EQUAL_STRING("0011", g_msg.pair_confirm.nonce);
  TEST_ASSERT_EQUAL_STRING("ff", g_msg.pair_confirm.mac);
}

void test_parse_config_partial() {
  TEST_ASSERT_EQUAL(MsgType::Config,
                    parse(R"({"t":"config","moonraker":{"url":"http://printer.local:7125"},"display":{"brightness":180}})"));
  const ConfigMsg& c = g_msg.config;
  // Old single-printer config: Klipper first, then the Bambu.
  TEST_ASSERT_TRUE(c.has_printers);
  TEST_ASSERT_EQUAL_UINT8(2, c.printers.count);
  TEST_ASSERT_EQUAL(int(PrinterKind::Klipper), int(c.printers.slots[0].kind));
  TEST_ASSERT_EQUAL_STRING("http://printer.local:7125", c.printers.slots[0].url);
  TEST_ASSERT_EQUAL(int(PrinterKind::Bambu), int(c.printers.slots[1].kind));
  TEST_ASSERT_TRUE(c.has_brightness);
  TEST_ASSERT_EQUAL_UINT8(180, c.brightness);
  TEST_ASSERT_FALSE(c.has_idle_dim);

  parse(R"({"t":"config","moonraker":{"url":""}})");
  TEST_ASSERT_EQUAL_UINT8(1, g_msg.config.printers.count);
  TEST_ASSERT_EQUAL(int(PrinterKind::Bambu), int(g_msg.config.printers.slots[0].kind));
  parse(R"({"t":"config","display":{"brightness":10}})");
  TEST_ASSERT_FALSE(g_msg.config.has_printers);
}

void test_parse_config_printers() {
  TEST_ASSERT_EQUAL(MsgType::Config,
                    parse(R"({"t":"config","moonraker":{"url":"http://old:7125"},"printers":[)"
                          R"({"kind":"klipper","name":"SV06","url":"http://sv06.local","key":"k1"},)"
                          R"({"kind":"laser","name":"Unknown"},)"
                          R"({"kind":"bambu","name":"A1 mini","serial":"ignored"},)"
                          R"({"kind":"octoprint","name":"Ender","url":"http://ender"}]})"));
  const PrinterList& l = g_msg.config.printers;
  TEST_ASSERT_TRUE(g_msg.config.has_printers);
  TEST_ASSERT_EQUAL_UINT8(3, l.count);  // the unknown kind is skipped; "printers" wins over "moonraker"
  TEST_ASSERT_EQUAL(int(PrinterKind::Klipper), int(l.slots[0].kind));
  TEST_ASSERT_EQUAL_STRING("SV06", l.slots[0].name);
  TEST_ASSERT_EQUAL_STRING("http://sv06.local", l.slots[0].url);
  TEST_ASSERT_EQUAL_STRING("k1", l.slots[0].key);
  TEST_ASSERT_EQUAL(int(PrinterKind::Bambu), int(l.slots[1].kind));
  TEST_ASSERT_EQUAL_STRING("A1 mini", l.slots[1].name);
  TEST_ASSERT_EQUAL_STRING("", l.slots[1].url);
  TEST_ASSERT_EQUAL(int(PrinterKind::OctoPrint), int(l.slots[2].kind));

  // At most six; an empty list clears them all.
  parse(R"({"t":"config","printers":[{"kind":"bambu"},{"kind":"bambu"},{"kind":"bambu"},)"
        R"({"kind":"bambu"},{"kind":"bambu"},{"kind":"bambu"},{"kind":"bambu"}]})");
  TEST_ASSERT_EQUAL_UINT8(kMaxPrinters, g_msg.config.printers.count);
  parse(R"({"t":"config","printers":[]})");
  TEST_ASSERT_TRUE(g_msg.config.has_printers);
  TEST_ASSERT_EQUAL_UINT8(0, g_msg.config.printers.count);
}

void test_parse_bambu_slot() {
  parse(R"({"t":"bambu","phase":"idle"})");
  TEST_ASSERT_EQUAL_INT8(-1, g_msg.slot);
  parse(R"({"t":"bambu","slot":3,"phase":"idle"})");
  TEST_ASSERT_EQUAL_INT8(3, g_msg.slot);
  parse(R"({"t":"bambu","slot":6,"phase":"idle"})");
  TEST_ASSERT_EQUAL_INT8(-2, g_msg.slot);
}

void test_parse_bambu_full() {
  TEST_ASSERT_EQUAL(MsgType::Bambu,
                    parse(R"({"t":"bambu","phase":"printing","file":"Cable clip v2","pct":42,"remain_min":73,)"
                          R"("layer":57,"layers":210,"nozzle":219.94,"nozzle_target":220,"bed":64.97,"bed_target":65,)"
                          R"("color":"#00AE42","error":"HMS 0700_8000_0002_0001","token_expired":false})"));
  const BambuState& b = g_msg.bambu;
  TEST_ASSERT_EQUAL(int(BambuPhase::Printing), int(b.phase));
  TEST_ASSERT_EQUAL_STRING("Cable clip v2", b.filename);
  TEST_ASSERT_EQUAL(42, b.percent);
  TEST_ASSERT_EQUAL(73, b.remaining_min);
  TEST_ASSERT_EQUAL(57, b.layer);
  TEST_ASSERT_EQUAL(210, b.layer_total);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 219.94f, b.nozzle);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 220.0f, b.nozzle_target);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 64.97f, b.bed);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 65.0f, b.bed_target);
  TEST_ASSERT_EQUAL_HEX32(0xFF00AE42u, b.ams_color);
  TEST_ASSERT_EQUAL_STRING("HMS 0700_8000_0002_0001", b.error);
  TEST_ASSERT_FALSE(b.token_expired);
}

void test_parse_bambu_phases_and_colours() {
  const struct { const char* s; BambuPhase p; } cases[] = {
      {"not_set_up", BambuPhase::NotSetUp}, {"offline", BambuPhase::Offline}, {"idle", BambuPhase::Idle},
      {"preparing", BambuPhase::Preparing}, {"printing", BambuPhase::Printing}, {"paused", BambuPhase::Paused},
      {"finished", BambuPhase::Finished},   {"failed", BambuPhase::Failed},     {"something_new", BambuPhase::Idle},
  };
  for (const auto& c : cases) {
    char json[96];
    snprintf(json, sizeof json, R"({"t":"bambu","phase":"%s"})", c.s);
    TEST_ASSERT_EQUAL(MsgType::Bambu, parse(json));
    TEST_ASSERT_EQUAL_MESSAGE(int(c.p), int(g_msg.bambu.phase), c.s);
  }
  // No phase: nothing is set up. Black is a real colour (alpha set); "" is none.
  parse(R"({"t":"bambu","color":"#000000","token_expired":true})");
  TEST_ASSERT_EQUAL(int(BambuPhase::NotSetUp), int(g_msg.bambu.phase));
  TEST_ASSERT_EQUAL_HEX32(0xFF000000u, g_msg.bambu.ams_color);
  TEST_ASSERT_TRUE(g_msg.bambu.token_expired);
  parse(R"({"t":"bambu","phase":"idle","color":""})");
  TEST_ASSERT_EQUAL_HEX32(0u, g_msg.bambu.ams_color);
  parse(R"({"t":"bambu","phase":"idle","color":"#zz"})");
  TEST_ASSERT_EQUAL_HEX32(0u, g_msg.bambu.ams_color);
}

void test_parse_ota_begin() {
  TEST_ASSERT_EQUAL(MsgType::OtaBegin, parse(R"({"t":"ota_begin","size":1234567,"sha256":"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"})"));
  TEST_ASSERT_EQUAL_UINT32(1234567, g_msg.ota_begin.size);
  TEST_ASSERT_EQUAL_STRING("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef", g_msg.ota_begin.sha256);
  TEST_ASSERT_EQUAL(MsgType::OtaEnd, parse(R"({"t":"ota_end"})"));
}

void test_write_cmd_launch_slot() {
  char buf[64];
  size_t n = protocol_write_cmd(buf, sizeof buf, "app.launch", 2);
  TEST_ASSERT_EQUAL_STRING(R"({"t":"cmd","cmd":"app.launch","slot":2})", buf);
  TEST_ASSERT_EQUAL(strlen(buf), n);
  protocol_write_cmd(buf, sizeof buf, "media.next", -1);
  TEST_ASSERT_EQUAL_STRING(R"({"t":"cmd","cmd":"media.next"})", buf);
  protocol_write_cmd(buf, sizeof buf, "media.volume", 40);
  TEST_ASSERT_EQUAL_STRING(R"({"t":"cmd","cmd":"media.volume","value":40})", buf);
  TEST_ASSERT_EQUAL(0, protocol_write_cmd(buf, 8, "media.next", -1));
}

void test_frame_header() {
  uint8_t f[5 + 2] = {0x01, 0x78, 0x56, 0x34, 0x12, 0xAA, 0xBB};
  FrameHeader h;
  TEST_ASSERT_TRUE(protocol_frame_header(f, sizeof f, h));
  TEST_ASSERT_EQUAL(FrameKind::Art, h.kind);
  TEST_ASSERT_EQUAL_HEX32(0x12345678, h.id);
  TEST_ASSERT_EQUAL(2, h.payload_len);
  TEST_ASSERT_EQUAL_PTR(f + 5, h.payload);
  TEST_ASSERT_FALSE(protocol_frame_header(f, 4, h));
  f[0] = 0x09;
  TEST_ASSERT_FALSE(protocol_frame_header(f, sizeof f, h));
}

void test_pair_code_range() {
  uint32_t a = pairing_new_code(rng_zero);
  uint32_t b = pairing_new_code(rng_max);
  TEST_ASSERT_TRUE(a >= 100000 && a <= 999999);
  TEST_ASSERT_TRUE(b >= 100000 && b <= 999999);
}

void test_pair_derive_key_known_vector() {
  uint8_t key[32];
  TEST_ASSERT_TRUE(pairing_derive_key(123456, "00112233445566778899aabbccddeeff", key));
  char hex[65];
  for (int i = 0; i < 32; ++i) snprintf(hex + i * 2, 3, "%02x", key[i]);
  TEST_ASSERT_EQUAL_STRING("77ada289ffb9318a53a087b097970a068fb60046d95de4ba1f9f51f80552e623", hex);
}

void test_pair_check_rejects_wrong_mac() {
  uint8_t key[32];
  for (int i = 0; i < 32; ++i) key[i] = i;
  TEST_ASSERT_FALSE(pairing_check(key, "0123456789abcdef",
                                  "5307f8dbf6502f6902556d4bb5ecac10b1ed5666c5cd08dab8ace1d813ca2cdb"));
  TEST_ASSERT_FALSE(pairing_check(key, "0123456789abcdef", "5307"));
  TEST_ASSERT_FALSE(pairing_check(key, "0123456789abcdef", ""));
  TEST_ASSERT_FALSE(pairing_check(key, "0123456789abcdef", nullptr));
}

void test_pair_check_accepts_known_vector() {
  uint8_t key[32];
  for (int i = 0; i < 32; ++i) key[i] = i;
  TEST_ASSERT_TRUE(pairing_check(key, "0123456789abcdef",
                                 "5307f8dbf6502f6902556d4bb5ecac10b1ed5666c5cd08dab8ace1d813ca2cda"));
  TEST_ASSERT_TRUE(pairing_check(key, "0123456789abcdef",
                                 "5307F8DBF6502F6902556D4BB5ECAC10B1ED5666C5CD08DAB8ACE1D813CA2CDA"));
}

void test_apps_more_than_six_clamped() {
  std::string json = R"({"t":"apps","apps":[)";
  for (int i = 0; i < 9; ++i) {
    if (i) json += ",";
    json += R"({"slot":)" + std::to_string(i) + R"(,"name":"App )" + std::to_string(i) + R"(","icon_id":)" +
            std::to_string(100 + i) + "}";
  }
  json += "]}";
  TEST_ASSERT_EQUAL(MsgType::Apps, protocol_parse(json.c_str(), json.size(), g_msg));
  TEST_ASSERT_EQUAL_UINT8(6, g_msg.apps.count);
  TEST_ASSERT_EQUAL_STRING("App 5", g_msg.apps.slots[5].name);
  TEST_ASSERT_EQUAL_UINT32(105, g_msg.apps.slots[5].icon_id);
}

void test_pair_throttle_locks_out_after_burned_code() {
  PairThrottle t;
  TEST_ASSERT_TRUE(t.allowed(1000));
  t.burned(1000);  // three wrong guesses used up a code
  TEST_ASSERT_FALSE(t.allowed(1000));
  TEST_ASSERT_FALSE(t.allowed(1000 + 29999));
  TEST_ASSERT_TRUE(t.allowed(1000 + 30000));
}

void test_pair_throttle_cooldown_doubles_and_caps() {
  PairThrottle t;
  uint32_t now = 0;
  uint32_t expect_s = 30;
  for (int i = 0; i < 12; ++i) {
    t.burned(now);
    TEST_ASSERT_FALSE(t.allowed(now + expect_s * 1000 - 1));
    TEST_ASSERT_TRUE(t.allowed(now + expect_s * 1000));
    now += expect_s * 1000;
    expect_s = expect_s * 2 > 3600 ? 3600 : expect_s * 2;
  }
}

void test_pair_throttle_reset_after_success() {
  PairThrottle t;
  t.burned(0);
  t.burned(30000);
  t.reset();
  TEST_ASSERT_TRUE(t.allowed(30000));
  t.burned(30000);
  TEST_ASSERT_TRUE(t.allowed(60000));  // back to the first 30 s step
}

void test_pair_throttle_survives_millis_wrap() {
  PairThrottle t;
  t.burned(0xFFFFF000u);
  TEST_ASSERT_FALSE(t.allowed(0x00001000u));
  TEST_ASSERT_TRUE(t.allowed(0xFFFFF000u + 30000u));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_parse_stats_full);
  RUN_TEST(test_parse_stats_missing_cpu_temp_is_nan);
  RUN_TEST(test_parse_stats_fans);
  RUN_TEST(test_parse_stats_missing_fans_are_nan);
  RUN_TEST(test_parse_media_truncates_long_title_utf8_safe);
  RUN_TEST(test_parse_media_missing_position_is_unknown);
  RUN_TEST(test_parse_unknown_type);
  RUN_TEST(test_parse_malformed_json_returns_unknown_no_crash);
  RUN_TEST(test_parse_newer_hello_flagged);
  RUN_TEST(test_parse_auth_and_pair_confirm);
  RUN_TEST(test_parse_config_partial);
  RUN_TEST(test_parse_config_printers);
  RUN_TEST(test_parse_bambu_slot);
  RUN_TEST(test_parse_ota_begin);
  RUN_TEST(test_write_cmd_launch_slot);
  RUN_TEST(test_frame_header);
  RUN_TEST(test_pair_code_range);
  RUN_TEST(test_pair_derive_key_known_vector);
  RUN_TEST(test_pair_check_rejects_wrong_mac);
  RUN_TEST(test_pair_check_accepts_known_vector);
  RUN_TEST(test_apps_more_than_six_clamped);
  RUN_TEST(test_parse_bambu_full);
  RUN_TEST(test_parse_bambu_phases_and_colours);
  RUN_TEST(test_pair_throttle_locks_out_after_burned_code);
  RUN_TEST(test_pair_throttle_cooldown_doubles_and_caps);
  RUN_TEST(test_pair_throttle_reset_after_success);
  RUN_TEST(test_pair_throttle_survives_millis_wrap);
  return UNITY_END();
}
