#include <unity.h>

#include <cstring>

#include "bus.h"
#include "page_registry.h"
#include "printer_slot.h"
#include "stale.h"

namespace {
int g_hits[10];
void count_cb(Topic, const void* payload, void* ctx) {
  g_hits[reinterpret_cast<intptr_t>(ctx)] += *static_cast<const int*>(payload);
}
void noop() {}
void noop_create(void*) {}
PageInfo page(const char* id, uint8_t order) {
  return PageInfo{id, id, 0, order, noop_create, noop, noop};
}
}  // namespace

void setUp() {
  bus_reset();
  registry_reset();
  memset(g_hits, 0, sizeof(g_hits));
}
void tearDown() {}

void test_bus_delivers_to_all_subscribers() {
  bus_subscribe(Topic::Printer, count_cb, reinterpret_cast<void*>(0));
  bus_subscribe(Topic::Printer, count_cb, reinterpret_cast<void*>(1));
  bus_subscribe(Topic::Link, count_cb, reinterpret_cast<void*>(2));
  int v = 3;
  bus_publish(Topic::Printer, &v);
  TEST_ASSERT_EQUAL(3, g_hits[0]);
  TEST_ASSERT_EQUAL(3, g_hits[1]);
  TEST_ASSERT_EQUAL(0, g_hits[2]);
}

void test_bus_ignores_ninth_subscriber() {
  for (intptr_t i = 0; i < 9; ++i) bus_subscribe(Topic::Media, count_cb, reinterpret_cast<void*>(i));
  int v = 1;
  bus_publish(Topic::Media, &v);
  for (int i = 0; i < 8; ++i) TEST_ASSERT_EQUAL(1, g_hits[i]);
  TEST_ASSERT_EQUAL(0, g_hits[8]);
}

void test_registry_sorts_by_order_stable() {
  registry_add(page("b", 2));
  registry_add(page("a", 1));
  registry_add(page("c", 2));
  TEST_ASSERT_EQUAL(3, registry_count());
  TEST_ASSERT_EQUAL_STRING("a", registry_at(0).id);
  TEST_ASSERT_EQUAL_STRING("b", registry_at(1).id);
  TEST_ASSERT_EQUAL_STRING("c", registry_at(2).id);
}

void test_stale_before_first_touch_is_stale() {
  StaleTracker t(10000);
  TEST_ASSERT_FALSE(t.ever_seen());
  TEST_ASSERT_TRUE(t.stale(0));
  TEST_ASSERT_TRUE(t.stale(5));
}

void test_stale_after_timeout() {
  StaleTracker t(10000);
  t.touch(0);
  TEST_ASSERT_TRUE(t.ever_seen());
  TEST_ASSERT_FALSE(t.stale(9999));
  TEST_ASSERT_TRUE(t.stale(10001));
}

void test_stale_handles_millis_wrap() {
  StaleTracker t(10000);
  t.touch(0xFFFFF000u);
  TEST_ASSERT_FALSE(t.stale(0x00000100u));
}

void test_printers_by_relevance_active_first_in_user_order() {
  using A = PrinterActivity;
  const A act[] = {A::None, A::Paused, A::None, A::Printing, A::Error, A::None};
  uint8_t out[6];
  TEST_ASSERT_EQUAL(6, printers_by_relevance(act, 6, out));
  const uint8_t want[] = {1, 3, 4, 0, 2, 5};
  TEST_ASSERT_EQUAL_UINT8_ARRAY(want, out, 6);
}

void test_printers_pill_prefers_printing_then_paused_then_error() {
  using A = PrinterActivity;
  const A a[] = {A::Error, A::Paused, A::Printing, A::Printing};
  TEST_ASSERT_EQUAL(2, printers_pill_slot(a, 4));
  const A b[] = {A::Error, A::None, A::Paused};
  TEST_ASSERT_EQUAL(2, printers_pill_slot(b, 3));
  const A c[] = {A::None, A::Error};
  TEST_ASSERT_EQUAL(1, printers_pill_slot(c, 2));
  const A d[] = {A::None};
  TEST_ASSERT_EQUAL(-1, printers_pill_slot(d, 1));
  TEST_ASSERT_EQUAL(-1, printers_pill_slot(d, 0));
}

void test_printer_kind_names() {
  TEST_ASSERT_EQUAL(int(PrinterKind::Klipper), int(printer_kind("klipper")));
  TEST_ASSERT_EQUAL(int(PrinterKind::Bambu), int(printer_kind("bambu")));
  TEST_ASSERT_EQUAL(int(PrinterKind::OctoPrint), int(printer_kind("octoprint")));
  TEST_ASSERT_EQUAL(int(PrinterKind::None), int(printer_kind("Klipper")));
  TEST_ASSERT_EQUAL(int(PrinterKind::None), int(printer_kind(nullptr)));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_bus_delivers_to_all_subscribers);
  RUN_TEST(test_bus_ignores_ninth_subscriber);
  RUN_TEST(test_registry_sorts_by_order_stable);
  RUN_TEST(test_stale_before_first_touch_is_stale);
  RUN_TEST(test_stale_after_timeout);
  RUN_TEST(test_stale_handles_millis_wrap);
  RUN_TEST(test_printers_by_relevance_active_first_in_user_order);
  RUN_TEST(test_printers_pill_prefers_printing_then_paused_then_error);
  RUN_TEST(test_printer_kind_names);
  return UNITY_END();
}
