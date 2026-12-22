// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>

namespace XsUpload402 {
using U = std::uint64_t;
constexpr U MiB = 1024 * 1024;
// No changes to hard throttling, reclamation, or the frame submission.
// At 48 MiB one staging block beyond the soft target can remain live
// through the next normal submission. Keep 128 MiB over the 512 MiB
// pressure guard. Re-evaluate after every image, including the block
// that would take us to 64 MiB. Unknown budgets always fall through.
constexpr bool Join(U soft, U pressure, U left, bool valid) noexcept {
    return valid && soft == 32 * MiB && pressure > soft &&
           pressure <= 48 * MiB && left >= 640 * MiB;
}
inline std::atomic<U> joined{}, soft{}, submissions{}, submit_us{}, queue_us{};
using Clock=std::chrono::steady_clock;
struct Timed {
    std::atomic<U>& total;
    Clock::time_point start=Clock::now();
    ~Timed() {
        const auto us=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();
        total.fetch_add(U(us),std::memory_order_relaxed);
    }
};
}
