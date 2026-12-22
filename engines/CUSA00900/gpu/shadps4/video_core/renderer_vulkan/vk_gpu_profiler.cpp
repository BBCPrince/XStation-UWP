// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <string>
extern "C" __declspec(dllimport) unsigned long long __stdcall GetTickCount64(void); // audit round 3

#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace Vulkan {

void GpuProfiler::Init(const Instance& instance, Scheduler& scheduler) {
    const char* env = std::getenv("BB_GPU_PROFILE");
    bool on = env && env[0] == '1';
    if (!on) { // audit round 3: or game-user/gpu-profile.txt
        if (const char* dir = std::getenv("BB_GPU_USER_DIR"); dir && *dir) {
            if (FILE* file = std::fopen((std::string{dir} + "\\gpu-profile.txt").c_str(), "rb")) {
                std::fclose(file);
                on = true;
            }
        }
    }
    if (!on || instance_ptr) {
        return;
    }
    instance_ptr = new GpuProfiler(instance, scheduler);
}

GpuProfiler::GpuProfiler(const Instance& instance, Scheduler& scheduler_)
    : device{instance.GetDevice()}, scheduler{scheduler_} {
    const vk::QueryPoolCreateInfo info = {
        .queryType = vk::QueryType::eTimestamp,
        .queryCount = NumSlices * SliceQueries,
    };
    pool = Check<"create timestamp query pool">(device.createQueryPoolUnique(info));
    device.resetQueryPool(*pool, 0, NumSlices * SliceQueries);
    period_ns = instance.GetPhysicalDevice().getProperties().limits.timestampPeriod;
    for (auto& k : keys) {
        k.reserve(SliceQueries);
    }
    std::printf("GPU profile: on (timestamp period %.2f ns)\n", period_ns);
}

void GpuProfiler::WriteTimestamp(u64 key) {
    if (used[slice] + 1 >= SliceQueries) {
        return; // the frame's slice is full: the rest of the frame goes to the last label
    }
    // Outside render passes: radv_CmdWriteTimestamp2 crashed inside some. Marks sit where a
    // pass, dispatch or submission ends anyway.
    scheduler.EndRendering();
    const u32 query = slice * SliceQueries + used[slice]++;
    keys[slice].push_back(key);
    current = key;
    scheduler.Record([pool = *pool, query](vk::CommandBuffer cmdbuf) {
        cmdbuf.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, pool, query);
    });
}

void GpuProfiler::BeginFrame() {
    // Close the frame: one more timestamp without a label.
    if (used[slice] > 0 && used[slice] < SliceQueries) {
        scheduler.EndRendering();
        const u32 query = slice * SliceQueries + used[slice]++;
        scheduler.Record([pool = *pool, query](vk::CommandBuffer cmdbuf) {
            cmdbuf.writeTimestamp2(vk::PipelineStageFlagBits2::eAllCommands, pool, query);
        });
        pending[slice] = true;
    }
    slice = (slice + 1) % NumSlices;
    // The oldest slice: its frame was submitted four frames ago.
    if (pending[slice]) {
        Collect(slice);
    }
    if (used[slice]) {
        device.resetQueryPool(*pool, slice * SliceQueries, used[slice]);
    }
    used[slice] = 0;
    keys[slice].clear();
    pending[slice] = false;
    Print();
}

void GpuProfiler::Collect(u32 which) {
    const u32 count = used[which];
    std::vector<u64> stamps(count);
    // Four frames on this is complete unless the GPU lags that far: then wait for it.
    const auto result = device.getQueryPoolResults(
        *pool, which * SliceQueries, count, count * sizeof(u64), stamps.data(), sizeof(u64),
        vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWait);
    if (result != vk::Result::eSuccess) {
        return;
    }
    { // audit round 3: a slow frame on its own line
        static u64 previous_end = 0;
        if (count >= 2) {
            const double frame_ms = double(stamps[count - 1] - stamps[0]) * period_ns / 1e6;
            const double gap_ms = previous_end && stamps[0] > previous_end
                                      ? double(stamps[0] - previous_end) * period_ns / 1e6 : 0.0;
            previous_end = stamps[count - 1];
            if (frame_ms > 100.0 || gap_ms > 100.0) {
                u32 top[3] = {0, 0, 0};
                double top_ms[3] = {-1.0, -1.0, -1.0};
                for (u32 i = 0; i + 1 < count; ++i) {
                    const double ms = double(stamps[i + 1] - stamps[i]) * period_ns / 1e6;
                    for (u32 j = 0; j < 3; ++j) {
                        if (ms > top_ms[j]) {
                            for (u32 k = 2; k > j; --k) {
                                top_ms[k] = top_ms[k - 1];
                                top[k] = top[k - 1];
                            }
                            top_ms[j] = ms;
                            top[j] = i;
                            break;
                        }
                    }
                }
                std::printf("GPU profile: slow frame %.1f ms, GPU gap before it %.1f ms, %u segments, tick=%llu (4 frames late);"
                            " %.1f ms #%u %s; %.1f ms #%u %s; %.1f ms #%u %s\n", frame_ms, gap_ms, count - 1,
                            (unsigned long long)GetTickCount64(),
                            top_ms[0], top[0], top_ms[0] >= 0 ? described[keys[which][top[0]]].c_str() : "",
                            top_ms[1], top[1], top_ms[1] >= 0 ? described[keys[which][top[1]]].c_str() : "",
                            top_ms[2], top[2], top_ms[2] >= 0 ? described[keys[which][top[2]]].c_str() : "");
                std::fflush(stdout);
            }
        }
    }
    for (u32 i = 0; i + 1 < count; ++i) {
        const double ms = double(stamps[i + 1] - stamps[i]) * period_ns / 1e6;
        auto& total = totals[keys[which][i]];
        total.ms += ms;
        ++total.segments;
    }
    ++frames;
}

void GpuProfiler::Print() {
    const auto now = std::chrono::steady_clock::now();
    if (now - window < std::chrono::seconds(5) || frames == 0) {
        return;
    }
    window = now;
    std::vector<std::pair<u64, Total>> sorted(totals.begin(), totals.end());
    std::ranges::sort(sorted, [](const auto& a, const auto& b) { return a.second.ms > b.second.ms; });
    double sum = 0;
    for (const auto& [key, total] : sorted) {
        sum += total.ms;
    }
    std::printf("GPU profile: %.2f ms/frame over %llu frames, %zu labels\n", sum / frames,
                static_cast<unsigned long long>(frames), sorted.size());
    for (size_t i = 0; i < std::min<size_t>(sorted.size(), 30); ++i) {
        const auto& [key, total] = sorted[i];
        std::printf("  %6.3f ms/frame %5.1f/frame  %s\n", total.ms / frames,
                    double(total.segments) / frames, described[key].c_str());
    }
    totals.clear();
    frames = 0;
}

} // namespace Vulkan
