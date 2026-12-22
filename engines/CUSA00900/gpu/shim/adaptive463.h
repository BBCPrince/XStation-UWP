// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace Adaptive463 {
using Clock = std::chrono::steady_clock;
using Us = std::chrono::microseconds;

constexpr bool Enabled(int setting, bool regular, int mode, int rate, unsigned slots) {
    return setting == '1' && regular && mode == '2' && rate == 59940 && slots == 6;
}

// Per game-frame producer. All six slots remain in circulation and every
// handoff goes through the original queue and GPU completion checks.
struct Policy {
    static constexpr int settle = 90;
    static constexpr int period = 16683;
    static constexpr int step = 2200;
    int calm = 0;
    int pressure = 0;
    bool shorter = false;
    bool Choose(long long work) {
        // Exclude time spent waiting for a frame slot, including our own hold.
        // Restore the spare immediately after a missed budget or clustered
        // near misses. Do not repeatedly switch on the edge of the budget.
        if (work >= 15000) pressure += 2;
        else if (pressure) --pressure;
        if (work <= 0 || work > 18500 || pressure >= 6) {
            *this = {};
        } else if (!shorter && ++calm >= settle) {
            shorter = true;
        }
        return shorter;
    }
};

struct Producer {
    Policy policy{};
    Clock::time_point granted{};
    unsigned n{}, target5{}, held5{}, switches{}, misses{}, urgent{};
    long long workMax{};
    template<typename Queue>
    void Before(std::mutex& mutex, std::condition_variable& cv, Queue& free) {
        const auto now = Clock::now();
        const auto work = granted == Clock::time_point{} ? 0 :
            std::chrono::duration_cast<Us>(now - granted).count();
        if (work > workMax) workMax = work;
        const bool prev = policy.shorter;
        const bool shorten = policy.Choose(work);
        switches += prev != shorten;
        urgent += work > 18500;
        ++n;
        if (!shorten) return;
        ++target5;
        // A soft cap only. While draining, defer each next producer by
        // at most one normal period plus a small step from the last grant.
        // No frame is discarded. A stalled consumer cannot block this
        // optional wait indefinitely. Only GetRenderFrame removes a slot.
        std::unique_lock lock{mutex};
        const auto until = granted + Us(Policy::period + Policy::step);
        if (free.size() > 1 || cv.wait_until(lock, until, [&]{return free.size() > 1;})) {
            ++held5;
        } else {
            ++misses;
        }
    }
    void Granted() { granted = Clock::now(); }
    void ClearStats() {
        n = target5 = held5 = switches = misses = urgent = 0;
        workMax = 0;
    }
};
} // namespace Adaptive463
