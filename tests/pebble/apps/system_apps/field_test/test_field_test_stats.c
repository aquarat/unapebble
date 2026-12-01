/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include <apps/system/field_test/stats.h>
#include <clar.h>

void test_field_test_stats__initialize(void) {
}

void test_field_test_stats__cleanup(void) {
}

void test_field_test_stats__diff_skips_missing_readings(void) {
  FtDiff d = {0};

  cl_assert(ft_diff_add(&d, 70, 72));
  cl_assert(!ft_diff_add(&d, 0, 72));
  cl_assert(!ft_diff_add(&d, 70, 0));
  cl_assert(ft_diff_add(&d, 75, 72));
  cl_assert(ft_diff_add(&d, 80, 72));
  cl_assert_equal_i(d.n, 3);
  // |-2| + 3 + 8 = 13 over 3: 4.3
  cl_assert_equal_i(ft_diff_mad_x10(&d), 43);
  // -2 + 3 + 8 = 9 over 3: 3.0
  cl_assert_equal_i(ft_diff_bias_x10(&d), 30);
}

void test_field_test_stats__diff_empty_and_negative_bias(void) {
  FtDiff d = {0};

  cl_assert_equal_i(ft_diff_mad_x10(&d), 0);
  cl_assert_equal_i(ft_diff_bias_x10(&d), 0);
  ft_diff_add(&d, 60, 63);
  ft_diff_add(&d, 60, 62);
  // -5 over 2: -2.5
  cl_assert_equal_i(ft_diff_bias_x10(&d), -25);
  cl_assert_equal_i(ft_diff_mad_x10(&d), 25);
}

void test_field_test_stats__series_median_min_max(void) {
  uint16_t storage[5];
  FtSeries s;

  ft_series_init(&s, storage, 5);
  cl_assert_equal_i(ft_series_median(&s), 0);
  ft_series_add(&s, 30);
  ft_series_add(&s, 10);
  ft_series_add(&s, 50);
  ft_series_add(&s, 20);
  // 10 20 30 50: the lower middle
  cl_assert_equal_i(ft_series_median(&s), 20);
  ft_series_add(&s, 40);
  cl_assert_equal_i(ft_series_median(&s), 30);
  cl_assert_equal_i(ft_series_min(&s), 10);
  cl_assert_equal_i(ft_series_max(&s), 50);
  ft_series_add(&s, 60);
  cl_assert_equal_i(s.n, 5);
  cl_assert_equal_i(s.dropped, 1);
}

void test_field_test_stats__hrv_steady_and_alternating(void) {
  static FtHrv h;
  FtHrvStats st;

  ft_hrv_init(&h);
  // 800, 820, 800, 820...: successive differences of 20, SDNN 10.3 (n-1)
  for (int i = 0; i < 20; i++) {
    cl_assert(ft_hrv_add(&h, i % 2 ? 820 : 800));
  }
  ft_hrv_stats(&h, &st);
  cl_assert_equal_i(st.intervals, 20);
  cl_assert_equal_i(st.mean_ms, 810);
  cl_assert_equal_i(st.rmssd_ms, 20);
  cl_assert_equal_i(st.sdnn_ms, 10);
  cl_assert_equal_i(st.successive, 19);
  cl_assert_equal_i(st.rejected_pct, 0);
}

void test_field_test_stats__hrv_rejects_artefacts_and_breaks_runs(void) {
  static FtHrv h;
  FtHrvStats st;

  ft_hrv_init(&h);
  cl_assert(ft_hrv_add(&h, 1000));
  cl_assert(ft_hrv_add(&h, 1010));
  // A missed beat: twice as long
  cl_assert(!ft_hrv_add(&h, 2000 + 1));
  // Out of range
  cl_assert(!ft_hrv_add(&h, 250));
  // Starts a new run, not adjacent to 1010
  cl_assert(ft_hrv_add(&h, 1100));
  cl_assert(ft_hrv_add(&h, 1090));
  // More than 20% from 1090
  cl_assert(!ft_hrv_add(&h, 1400));
  ft_hrv_stats(&h, &st);
  cl_assert_equal_i(st.intervals, 4);
  // Adjacent pairs: 1000-1010 and 1100-1090, both 10
  cl_assert_equal_i(st.successive, 2);
  cl_assert_equal_i(st.rmssd_ms, 10);
  cl_assert_equal_i(st.rejected_pct, 43);
}

void test_field_test_stats__hrv_break_after_a_lost_reading(void) {
  static FtHrv h;
  FtHrvStats st;

  ft_hrv_init(&h);
  ft_hrv_add(&h, 800);
  ft_hrv_add(&h, 810);
  ft_hrv_break(&h);
  ft_hrv_add(&h, 900);
  ft_hrv_add(&h, 890);
  ft_hrv_stats(&h, &st);
  cl_assert_equal_i(st.successive, 2);
  cl_assert_equal_i(st.rmssd_ms, 10);
}

void test_field_test_stats__rr_and_errors(void) {
  cl_assert_equal_i(ft_rr1024_to_ms(1024), 1000);
  cl_assert_equal_i(ft_rr1024_to_ms(853), 833);
  cl_assert_equal_i(ft_error_pct_x10(103, 100), 30);
  cl_assert_equal_i(ft_error_pct_x10(97, 100), -30);
  cl_assert_equal_i(ft_error_pct_x10(0, 100), -1000);
  cl_assert_equal_i(ft_error_pct_x10(5, 0), 0);
  cl_assert_equal_i(ft_error_pct_x10(1005, 1000), 5);
}

void test_field_test_stats__angles(void) {
  cl_assert_equal_i(ft_angle_diff(10, 350), 20);
  cl_assert_equal_i(ft_angle_diff(350, 10), -20);
  cl_assert_equal_i(ft_angle_diff(180, 0), -180);
  cl_assert_equal_i(ft_angle_diff(90, 90), 0);
  cl_assert_equal_i(ft_angle_diff(270, 0), -90);
}

void test_field_test_stats__axes(void) {
  // Face up at rest: gravity reads -z
  cl_assert_equal_i(ft_axis_dominant(20, -30, -990), FtAxis_ZNeg);
  cl_assert(ft_axis_matches(FtAxis_ZNeg, 20, -30, -990));
  cl_assert(!ft_axis_matches(FtAxis_ZPos, 20, -30, -990));
  // 12 o'clock up: -y
  cl_assert_equal_i(ft_axis_dominant(0, -1000, 50), FtAxis_YNeg);
  // 40 degrees off the axis is too far: cos 40 = 0.77
  cl_assert(!ft_axis_matches(FtAxis_XPos, 766, 643, 0));
  // 20 degrees is near enough: cos 20 = 0.94
  cl_assert(ft_axis_matches(FtAxis_XPos, 940, 342, 0));
  cl_assert(!ft_axis_matches(FtAxis_XPos, 0, 0, 0));
  cl_assert_equal_s(ft_axis_name(FtAxis_YNeg), "-y");
}

void test_field_test_stats__isqrt(void) {
  cl_assert_equal_i(ft_isqrt(0), 0);
  cl_assert_equal_i(ft_isqrt(1), 1);
  cl_assert_equal_i(ft_isqrt(99), 9);
  cl_assert_equal_i(ft_isqrt(100), 10);
  cl_assert_equal_i(ft_isqrt(4000000000ULL), 63245);
}
