// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>

namespace vte::terminal {

// Keep both estimates warm. A wheel event can arrive between any two PTY
// reads, and a large idle batch should never become the first scroll budget.
struct InputBudget {
        static constexpr int64_t scroll_us = 1500;
        unsigned normal;
        unsigned scrolling;

        unsigned limit(bool active) const noexcept
        {
                return active ? std::min(normal, scrolling) : normal;
        }

        void observe(uint64_t bytes, int64_t elapsed, int64_t normal_us) noexcept
        {
                if (!bytes || elapsed <= 0)
                        return;
                auto const rate = double(bytes) / elapsed;
                auto const estimate = std::clamp(rate * normal_us, 4096., double(UINT32_MAX));
                normal = unsigned((normal + estimate) / 2);

                // Tiny replies are dominated by fixed costs. Don't let them
                // turn the next full tmux repaint into many small reads.
                if (bytes >= 4096 || elapsed > scroll_us) {
                        auto const target = std::clamp(rate * scroll_us, 4096., 1024. * 1024);
                        scrolling = unsigned((scrolling + target) / 2);
                }
        }
};

} // namespace vte::terminal
