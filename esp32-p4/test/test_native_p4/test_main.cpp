// Testes nativos da P4: ./tools/firmware.sh p4 pio test -e native
#include <unity.h>
#include <stdint.h>
#include <string.h>
#include <vector>
#include "core/rotate_band.h"
#include "core/frame_swap_guard.h"

void setUp() {}
void tearDown() {}

// Referências pixel a pixel (convenção do lv_draw_sw_rotate).
static void ref270(const uint16_t *s, uint16_t *d, int w, int h, int ss, int ds) {
  for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) d[x * ds + (h - 1 - y)] = s[y * ss + x];
}
static void ref90(const uint16_t *s, uint16_t *d, int w, int h, int ss, int ds) {
  for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) d[(w - 1 - x) * ds + y] = s[y * ss + x];
}

static void checkRotation(bool r270, int w, int h, int srcStride, int dstStride, int dstOffset) {
  std::vector<uint16_t> src(srcStride * h);
  for (size_t i = 0; i < src.size(); ++i) src[i] = (uint16_t)(i * 2654435761u >> 7);
  std::vector<uint16_t> got(dstStride * w + 8, 0xDEAD), want(dstStride * w + 8, 0xDEAD);
  if (r270) { rotateBand270(src.data(), got.data() + dstOffset, w, h, srcStride, dstStride);
              ref270(src.data(), want.data() + dstOffset, w, h, srcStride, dstStride); }
  else      { rotateBand90(src.data(), got.data() + dstOffset, w, h, srcStride, dstStride);
              ref90(src.data(), want.data() + dstOffset, w, h, srcStride, dstStride); }
  TEST_ASSERT_EQUAL_UINT16_ARRAY(want.data(), got.data(), want.size());   // inclui "não escreve fora"
}

void test_rotate270_matches_reference_fast_path() { checkRotation(true, 37, 64, 40, 72, 0); }
void test_rotate270_matches_reference_odd_height() { checkRotation(true, 16, 33, 16, 40, 0); }
void test_rotate270_matches_reference_unaligned_dst() { checkRotation(true, 12, 32, 12, 40, 1); }
void test_rotate90_matches_reference_fast_path() { checkRotation(false, 37, 64, 40, 72, 0); }
void test_rotate90_matches_reference_odd_height() { checkRotation(false, 16, 33, 16, 40, 0); }
void test_rotate90_matches_reference_unaligned_dst() { checkRotation(false, 12, 32, 12, 40, 1); }

// Girar 90° é girar 270° e depois 180°: a tela "de ponta-cabeça" mostra a mesma imagem.
void test_rotate90_is_rotate270_turned_180() {
  const int w = 20, h = 16, ds = h;
  std::vector<uint16_t> src(w * h);
  for (int i = 0; i < w * h; ++i) src[i] = (uint16_t)i;
  std::vector<uint16_t> a(w * ds), b(w * ds);
  rotateBand270(src.data(), a.data(), w, h, w, ds);
  rotateBand90(src.data(), b.data(), w, h, w, ds);
  for (int r = 0; r < w; ++r)
    for (int c = 0; c < h; ++c) TEST_ASSERT_EQUAL_UINT16(a[r * ds + c], b[(w - 1 - r) * ds + (h - 1 - c)]);
}

void test_align_rows_270_snaps_to_cache_lines() {
  const int off = bandAlignOffset(true, 720);          // 720 % 32 = 16
  TEST_ASSERT_EQUAL(16, off);
  int y1 = 20, y2 = 40;
  alignBandRows(y1, y2, off, 1279);
  TEST_ASSERT_EQUAL(16, y1);
  TEST_ASSERT_EQUAL(47, y2);
  TEST_ASSERT_EQUAL(0, (y1 - off) % 32);
  TEST_ASSERT_EQUAL(31, (y2 - off) % 32);
}

void test_align_rows_90_and_limits() {
  const int off = bandAlignOffset(false, 720);
  TEST_ASSERT_EQUAL(0, off);
  int y1 = 3, y2 = 715;
  alignBandRows(y1, y2, off, 719);
  TEST_ASSERT_EQUAL(0, y1);
  TEST_ASSERT_EQUAL(719, y2);                            // limitado ao fim da tela
  int a = 0, b = 0;
  alignBandRows(a, b, 16, 719);                          // borda antes do 0: limita em 0
  TEST_ASSERT_EQUAL(0, a);
  TEST_ASSERT_EQUAL(15, b);
}

void test_swap_guard_ok_frames() {
  FrameSwapGuard g;
  for (int i = 0; i < 100; ++i) TEST_ASSERT_EQUAL(FrameSwapGuard::OK, g.onFrame(true));
  TEST_ASSERT_EQUAL_UINT32(0, g.totalMisses());
}

void test_swap_guard_miss_forces_full_copy_then_recovers() {
  FrameSwapGuard g;
  TEST_ASSERT_EQUAL(FrameSwapGuard::RESYNC_FULL, g.onFrame(false));
  TEST_ASSERT_EQUAL(1, g.consecutiveMisses());
  TEST_ASSERT_EQUAL(FrameSwapGuard::RESYNC_FULL, g.onFrame(true));   // 1º quadro bom: ainda cheia
  TEST_ASSERT_EQUAL(FrameSwapGuard::OK, g.onFrame(true));
  TEST_ASSERT_EQUAL(0, g.consecutiveMisses());
  TEST_ASSERT_EQUAL_UINT32(1, g.totalMisses());
}

void test_swap_guard_restarts_only_after_sustained_stall() {
  FrameSwapGuard g(20);
  for (int i = 0; i < 19; ++i) TEST_ASSERT_EQUAL(FrameSwapGuard::RESYNC_FULL, g.onFrame(false));
  TEST_ASSERT_EQUAL(FrameSwapGuard::RESTART, g.onFrame(false));
}

void test_swap_guard_sporadic_misses_never_restart() {
  FrameSwapGuard g(20);
  for (int i = 0; i < 1000; ++i) {
    const FrameSwapGuard::Action a = g.onFrame(i % 7 != 0);          // 1 em 7 perdido, sem sequência
    TEST_ASSERT_NOT_EQUAL(FrameSwapGuard::RESTART, a);
  }
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_rotate270_matches_reference_fast_path);
  RUN_TEST(test_rotate270_matches_reference_odd_height);
  RUN_TEST(test_rotate270_matches_reference_unaligned_dst);
  RUN_TEST(test_rotate90_matches_reference_fast_path);
  RUN_TEST(test_rotate90_matches_reference_odd_height);
  RUN_TEST(test_rotate90_matches_reference_unaligned_dst);
  RUN_TEST(test_rotate90_is_rotate270_turned_180);
  RUN_TEST(test_align_rows_270_snaps_to_cache_lines);
  RUN_TEST(test_align_rows_90_and_limits);
  RUN_TEST(test_swap_guard_ok_frames);
  RUN_TEST(test_swap_guard_miss_forces_full_copy_then_recovers);
  RUN_TEST(test_swap_guard_restarts_only_after_sustained_stall);
  RUN_TEST(test_swap_guard_sporadic_misses_never_restart);
  return UNITY_END();
}
