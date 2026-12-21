// SPDX-License-Identifier: LGPL-3.0-or-later

#include "scroll-timing.hh"
#include <glib.h>

using namespace vte::terminal;

static void
input_budget()
{
        InputBudget budget{4096, 65536};
        // Same stream, switching into and out of scrolling between reads.
        for (int i = 0; i < 20; ++i)
                budget.observe(400000, 6000, 100000);
        auto const full = budget.limit(false);
        g_assert_cmpuint(full, >, 6000000);
        auto const active = budget.limit(true);
        g_assert_cmpuint(active, >=, 99000);
        g_assert_cmpuint(active, <=, 101000);
        budget.observe(0, 100, 100000);
        budget.observe(100, 0, 100000);
        g_assert_cmpuint(budget.limit(false), ==, full);
        budget.observe(1, 200, 100000);
        g_assert_cmpuint(budget.limit(true), ==, active);
        budget.observe(100000, 6000, 100000);
        g_assert_cmpuint(budget.limit(true), <, 70000);
        g_assert_cmpuint(budget.limit(false), >, 1000000);
}

static void
idle_budget()
{
        InputBudget budget{65536, 24000};
        g_assert_cmpuint(budget.idle_limit(5556), ==, 24000);
        g_assert_cmpuint(budget.idle_limit(1250), ==, 12000);
        g_assert_cmpuint(budget.idle_limit(500), ==, 0);
        g_assert_cmpuint(budget.idle_limit(-100), ==, 0);
        // A late idle dispatch must leave the intact batch to the tick.
        g_assert_cmpuint(budget.idle_limit(750), <, 8192);
        g_assert_cmpuint(budget.limit(true), ==, 24000);
        budget.normal = 4096;
        g_assert_cmpuint(budget.idle_limit(5556), ==, 4096);
}

static void
missed_frames()
{
        WheelTiming timing{};
        int64_t const start = 1000000;
        int64_t const duration = 155000;
        timing.frame = start;
        auto sample = [&](int tick) {
                auto const now = start + tick * 5556;
                auto const p = timing.progress(start, duration, now);
                g_assert_cmpfloat_with_epsilon(timing.progress(start, duration, now), p, 1e-12);
                g_assert_cmpfloat_with_epsilon(timing.progress(start, duration, now - 1), p, 1e-12);
                return p * duration;
        };

        for (int i = 1; i <= 5; ++i)
                g_assert_cmpfloat_with_epsilon(sample(i), i * 5556, 0.1);
        auto const first = sample(7);
        auto const second = sample(9);
        // Two adjacent late frames should both be softened. The old
        // single-interval estimate took the second gap as normal.
        g_assert_cmpfloat_with_epsilon(first - 5 * 5556, 6945, 0.1);
        g_assert_cmpfloat_with_epsilon(second - first, 6945, 0.1);

        auto last = second;
        for (int i = 11; i < 28; i += 2) {
                auto const p = sample(i);
                g_assert_cmpfloat(p, >, last);
                last = p;
        }
        g_assert_cmpint(timing.delay, ==, 0);
        g_assert_cmpfloat_with_epsilon(sample(28), duration, 0.1);
}

static void
retarget()
{
        WheelTiming timing{};
        timing.frame = 10000;
        timing.progress(10000, 155000, 16000);
        timing.progress(10000, 155000, 34000);
        g_assert_cmpint(timing.delay, >, 0);
        timing.retarget();
        g_assert_cmpfloat_with_epsilon(timing.progress(34000, 155000, 34000), 0., 1e-12);
        // The cadence survives a new wheel target.
        auto const p = timing.progress(34000, 155000, 52000);
        g_assert_cmpfloat_with_epsilon(p * 155000, 7500, 0.1);
}

static void
pacing()
{
        ScrollPacing pacing{};
        int64_t now = 1000000;
        auto draw = [&](int refresh, int cost) {
                now += refresh;
                pacing.painted(now, refresh, cost);
                pacing.painted(now, refresh, cost);
        };
        for (int i = 0; i < 5; ++i)
                draw(16667, 16000);
        g_assert_false(pacing.half_rate);
        for (int i = 0; i < 3; ++i)
                draw(5556, 4900);
        g_assert_false(pacing.defer(now + 5556));
        draw(5556, 4900);
        g_assert_true(pacing.defer(now + 5556));
        g_assert_false(pacing.defer(now + 11112));
        for (int i = 0; i < 8; ++i) {
                now += 5556;
                draw(5556, 1000);
        }
        g_assert_false(pacing.half_rate);
        for (int i = 0; i < 4; ++i)
                draw(5556, 4900);
        g_assert_true(pacing.half_rate);
        now += 200000;
        draw(5556, 4900);
        g_assert_false(pacing.half_rate);
}

int
main(int argc, char** argv)
{
        g_test_init(&argc, &argv, nullptr);
        g_test_add_func("/scroll/input-budget", input_budget);
        g_test_add_func("/scroll/idle-budget", idle_budget);
        g_test_add_func("/scroll/missed-frames", missed_frames);
        g_test_add_func("/scroll/retarget", retarget);
        g_test_add_func("/scroll/pacing", pacing);
        return g_test_run();
}
