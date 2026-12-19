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

int
main(int argc, char** argv)
{
        g_test_init(&argc, &argv, nullptr);
        g_test_add_func("/scroll/input-budget", input_budget);
        return g_test_run();
}
