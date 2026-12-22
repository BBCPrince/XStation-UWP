// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// XStation 0.1.4.430.  Each present carries a fence that the driver signals once the presented frame has
// been copied into the screen buffer (with one queue: once the queue has passed the present).
//   - One watcher thread waits for these fences in order and records how long each present took to get
//     there, so the delay in front of the screen is measured instead of estimated.
//   - Wait(): the GPU command thread, at the end of preparing a frame, waits until the newest presented
//     frame has reached the screen buffer (bounded).  With the driver presenting from its own queue this
//     is what keeps presented frames from piling up in front of the screen: at most one waits there.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include "bbport_process_memory.h"
#include "queue429.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Pace430 {
using U = unsigned long long;
inline U NowUs() {
    return U(std::chrono::duration_cast<std::chrono::microseconds>(
                 std::chrono::steady_clock::now().time_since_epoch())
                 .count());
}
constexpr int Ring = 16;
enum : int { Free, Submitted, Lost };
struct Entry {
    vk::Fence fence{};
    std::atomic<int> state{Free};
    U seq = 0;
    U present_us = 0;
};
struct Stats {
    unsigned waits = 0, timeouts = 0, skipped = 0, lost = 0, most = 0;
    U wait_us = 0, wait_max = 0;
};
inline Entry ring[Ring];
inline vk::Device device{};
inline std::atomic<int> started{0}; // 0 = not set up, 1 = running, -1 = unavailable
inline std::mutex mutex;
inline std::condition_variable work, done;
inline int order[Ring]; // submitted entries, oldest first (mutex)
inline int head = 0, count = 0;
inline U submitted_seq = 0, signaled_seq = 0; // (mutex)
inline Stats stats{};                           // (mutex)
inline int chosen = -1, next = 0;               // presenting thread only

inline void Watch() {
    constexpr unsigned Batch = 128;
    U copies[Batch], gaps[Batch];
    unsigned n = 0, batches = 0;
    U last = 0;
    for (;;) {
        int index;
        U seq, present;
        {
            std::unique_lock lk{mutex};
            work.wait(lk, [] { return count > 0; });
            index = order[head];
            seq = ring[index].seq;
            present = ring[index].present_us;
        }
        const vk::Result result = device.waitForFences(1, &ring[index].fence, VK_TRUE, 2'000'000'000ull);
        const U now = NowUs();
        const bool ok = result == vk::Result::eSuccess;
        if (ok) (void)device.resetFences(1, &ring[index].fence);
        Stats s{};
        bool full = false;
        {
            std::scoped_lock lk{mutex};
            head = (head + 1) % Ring;
            --count;
            signaled_seq = seq;
            ring[index].state.store(ok ? Free : Lost, std::memory_order_release);
            if (ok) {
                copies[n] = now - present;
                gaps[n] = last ? now - last : 0;
                last = now;
                full = ++n == Batch;
            } else {
                ++stats.lost;
            }
            if (full) {
                s = stats;
                stats = {};
            }
        }
        done.notify_all();
        if (!full) continue;
        if (Queue429::Detail()) { // every present of the batch: time since the previous arrival / from present call to arrival
            std::string text = "XsPaceA430 seq=" + std::to_string(seq - Batch + 1) + " end=" + std::to_string(now) + " :";
            for (unsigned i = 0; i < n; ++i) text += " " + std::to_string(gaps[i]) + "/" + std::to_string(copies[i]);
            std::printf("%s\n", text.c_str());
        }
        ++batches;
        std::sort(copies, copies + n);
        std::sort(gaps, gaps + n);
        std::printf("XsPace430 ms=%llu mode=%c n=%u copy p50=%llu p95=%llu max=%llu gap p05=%llu p50=%llu p95=%llu "
                    "wait n=%u avg=%llu max=%llu timeouts=%u skipped=%u lost=%u most=%u\n",
                    (U)BbProcessMemory::TickMilliseconds(), Queue429::Mode(), n, copies[n / 2], copies[n * 95 / 100],
                    copies[n - 1], gaps[n * 5 / 100], gaps[n / 2], gaps[n * 95 / 100], s.waits,
                    s.waits ? s.wait_us / s.waits : 0, s.wait_max, s.timeouts, s.skipped, s.lost, s.most);
        n = 0;
    }
}

// Presenting thread, right before the present call: the fence for this present, or none.
[[gnu::noinline]] inline vk::Fence Begin(vk::Device dev) noexcept {
    chosen = -1;
    if (!Queue429::Probe()) return {};
    int state = started.load(std::memory_order_acquire);
    if (state == 0) {
        device = dev;
        bool ok = true;
        for (auto& e : ring) {
            const vk::FenceCreateInfo info{};
            if (dev.createFence(&info, nullptr, &e.fence) != vk::Result::eSuccess) {
                ok = false;
                break;
            }
        }
        state = ok ? 1 : -1;
        started.store(state, std::memory_order_release);
        if (ok) std::thread{Watch}.detach();
        std::printf("XsPace430 setup=%d mode=%c\n", state, Queue429::Mode());
    }
    if (state != 1) return {};
    for (int i = 0; i < Ring; ++i) {
        const int index = (next + i) % Ring;
        if (ring[index].state.load(std::memory_order_acquire) == Free) {
            chosen = index;
            next = (index + 1) % Ring;
            ring[index].present_us = NowUs();
            return ring[index].fence;
        }
    }
    std::scoped_lock lk{mutex};
    ++stats.skipped;
    return {};
}
// Presenting thread, after the present call.  `taken`: the driver accepted the present (and the fence).
[[gnu::noinline]] inline void End(bool taken) noexcept {
    if (chosen < 0) return;
    const int index = chosen;
    chosen = -1;
    std::unique_lock lk{mutex};
    if (!taken) { // unknown whether the fence will ever be signaled: never use it again
        ring[index].state.store(Lost, std::memory_order_release);
        ++stats.lost;
        return;
    }
    ring[index].seq = ++submitted_seq;
    ring[index].state.store(Submitted, std::memory_order_release);
    order[(head + count) % Ring] = index;
    ++count;
    stats.most = std::max(stats.most, unsigned(count));
    lk.unlock();
    work.notify_one();
}
// GPU command thread, end of preparing a game frame.
[[gnu::noinline]] inline void Wait() noexcept {
    if (!Queue429::Pace() || started.load(std::memory_order_acquire) != 1) return;
    std::unique_lock lk{mutex};
    const U ahead = Queue429::Ahead();
    if (submitted_seq <= ahead) return;
    const U target = submitted_seq - ahead;
    if (signaled_seq >= target) return;
    const U begin = NowUs();
    const bool ok =
        done.wait_for(lk, std::chrono::milliseconds(34), [&] { return signaled_seq >= target; });
    const U waited = NowUs() - begin;
    ++stats.waits;
    stats.wait_us += waited;
    stats.wait_max = std::max(stats.wait_max, waited);
    if (!ok) ++stats.timeouts;
}
} // namespace Pace430
