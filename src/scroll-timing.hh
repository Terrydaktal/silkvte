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
        static constexpr int64_t reserve_us = 500;
        unsigned normal;
        unsigned scrolling;

        unsigned limit(bool active) const noexcept
        {
                return active ? std::min(normal, scrolling) : normal;
        }

        // An idle dispatch can run later than the read that scheduled it.
        // Leave half a millisecond for dispatch jitter and finishing the
        // update. Never split an already queued repaint to make it fit.
        unsigned idle_limit(int64_t remaining_us) const noexcept
        {
                if (remaining_us <= reserve_us)
                        return 0;
                auto const available = std::min(scroll_us, remaining_us - reserve_us);
                return std::min(normal, unsigned(uint64_t(scrolling) * available / scroll_us));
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

struct WheelTiming {
        std::array<int64_t, 5> intervals{};
        unsigned index{};
        int64_t frame{};
        int64_t delay{};

        // Keep the observed cadence when retargeting, but the new curve
        // already starts at the visible position and owes no extra time.
        void retarget() noexcept { delay = 0; }

        double progress(int64_t start, int64_t duration, int64_t now) noexcept
        {
                auto const last = std::max(start, frame);
                auto const elapsed = std::max(now, last) - start;
                if (elapsed >= duration)
                        return 1.;

                if (now > last) {
                        auto const delta = now - last;
                        // A native wheel event may arrive partway through a
                        // frame. Measure whole frames, not that first fraction.
                        if (intervals[0]) {
                                auto sorted = intervals;
                                std::sort(sorted.begin(), sorted.end());
                                auto const interval = sorted[2];
                                // Ignore isolated late frames when estimating
                                // cadence, but adapt to a sustained rate change.
                                if (delta > interval * 3 / 2)
                                        delay = std::min(3 * interval, delay + delta - interval * 5 / 4);
                                else
                                        delay = std::max<int64_t>(0, delay - delta / 4);
                                delay = std::min(delay, (duration - elapsed) / 2);
                        }
                        if (frame) {
                                auto const sample = now - frame;
                                if (!intervals[0])
                                        intervals.fill(sample);
                                intervals[index] = sample;
                                index = (index + 1) % intervals.size();
                        }
                        frame = now;
                }
                return double(elapsed - delay) / duration;
        }
};

// On fast displays only, coalesce animation requests if painting repeatedly
// consumes most of a refresh. New output and the final position always draw.
struct ScrollPacing {
        int64_t last_draw{};
        int64_t interval{};
        unsigned busy{}, light{};
        bool half_rate{};

        void painted(int64_t frame, int64_t refresh, int64_t cost) noexcept
        {
                if (frame == last_draw)
                        return;
                if (refresh <= 0 || refresh > 8500) {
                        *this = {};
                        return;
                }
                if (frame - last_draw > 100000 || std::abs(refresh - interval) > refresh / 8)
                        *this = {};
                interval = refresh;
                last_draw = frame;
                if (cost >= refresh * 4 / 5) {
                        light = 0;
                        if (!half_rate && ++busy >= 4)
                                half_rate = true;
                } else {
                        busy = 0;
                        if (half_rate && ++light >= 8)
                                half_rate = false;
                }
        }

        bool defer(int64_t frame) const noexcept
        {
                return half_rate && frame > last_draw && frame - last_draw < interval * 3 / 2;
        }
};

} // namespace vte::terminal
