#include "sync481.h"
#include "trace478.h"
#include "batch402.h"
#include "submit474.h"
#include "stage.h"
// SPDX-FileCopyrightText: Copyright 2025 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <thread>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <unordered_map>
#include <atomic>
#include <chrono>
#ifndef _WIN32
#include <dlfcn.h>
#endif
#include <functional>

#include "bbport_copy.h"
#include "retire.h"
#include "queue277.h"
#include "bbport_process_memory.h"
extern "C" char __ImageBase;
#include "bbport_fault_profile.h"
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "bbport_toggles.h"
#include "common/assert.h"
#include "common/debug.h"
#include "common/thread.h"
#include "imgui/renderer/texture_manager.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "bbport_threads.h"

namespace VideoCore {bool MapDense(const Vulkan::Scheduler*);}
namespace Vulkan {

std::mutex Scheduler::submit_mutex;

static constexpr std::array HostDescriptorPoolSizes{
    vk::DescriptorPoolSize{vk::DescriptorType::eUniformBuffer, 4096},
    vk::DescriptorPoolSize{vk::DescriptorType::eStorageBuffer, 8192},
    vk::DescriptorPoolSize{vk::DescriptorType::eSampledImage, 4096},
    vk::DescriptorPoolSize{vk::DescriptorType::eStorageImage, 4096},
    vk::DescriptorPoolSize{vk::DescriptorType::eSampler, 4096},
    vk::DescriptorPoolSize{vk::DescriptorType::eCombinedImageSampler, 4096},
};

Scheduler::Scheduler(const Instance& instance, bool threaded_recording)
    : instance{instance}, work_semaphore{instance}, command_pool{instance, &work_semaphore},
      host_descriptor_heap{instance, &work_semaphore, HostDescriptorPoolSizes} {
    // bbport: BB_VK_RECORD_THREAD=0 records on the calling thread.
    const char* env = std::getenv("BB_VK_RECORD_THREAD");
    if (threaded_recording && !(env && env[0] == '0')) {
        record_chunk = AcquireChunk();
        recorder_thread = std::jthread(std::bind_front(&Scheduler::RecorderThread, this));
        recording_threaded = true;
    }
#if TRACY_GPU_ENABLED
    profiler_scope = reinterpret_cast<tracy::VkCtxScope*>(std::malloc(sizeof(tracy::VkCtxScope)));
#endif
    AllocateWorkerCommandBuffers();
    priority_pending_ops_thread =
        std::jthread(std::bind_front(&Scheduler::PriorityPendingOpsThread, this));
}

Scheduler::~Scheduler() {
    if (recorder_thread.joinable()) {
        SyncRecording();
        recorder_thread.request_stop();
        recorder_cv.notify_all();
        recorder_thread.join();
    }
#if TRACY_GPU_ENABLED
    std::free(profiler_scope);
#endif
}

void Scheduler::BindHostDescriptors(vk::CommandBuffer cmdbuf, vk::PipelineBindPoint bind_point,
                                    vk::PipelineLayout layout, vk::DescriptorSetLayout set_layout,
                                    vk::ArrayProxy<const vk::WriteDescriptorSet> writes) {
    std::scoped_lock lock{host_descriptor_mutex};
    // Host passes can destroy and recreate layouts while this heap survives.
    // Drivers may recycle a raw layout handle for an incompatible layout; a
    // cached batch keyed by that handle would then return sets of the old type.
    const auto set = host_descriptor_heap.Commit(set_layout, false);
    std::vector<vk::WriteDescriptorSet> updates(writes.begin(), writes.end());
    for (auto& write : updates) {
        write.dstSet = set;
    }
    instance.GetDevice().updateDescriptorSets(updates, {});
    cmdbuf.bindDescriptorSets(bind_point, layout, 0, set, {});
}

void Scheduler::BeginRendering(const RenderState& new_state) {
    if (is_rendering && render_state == new_state) {
        return;
    }
    EndRendering();
    is_rendering = true;
    render_state = new_state;

    std::array<vk::RenderingAttachmentInfo, 8> color_attachments;
    for (u32 i = 0; i < render_state.num_color_attachments; ++i) {
        const auto& cb = render_state.color_attachments[i];
        color_attachments[i] = vk::RenderingAttachmentInfo{
            .imageView = cb.image_view,
            .imageLayout = cb.image_layout,
            .loadOp = cb.is_clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue = vk::ClearValue{.color = vk::ClearColorValue{.uint32 = cb.clear_value}},
        };
    }

    const auto& db = render_state.depth_stencil_attachment;
    const vk::RenderingAttachmentInfo depth_attachment = {
        .imageView = db.image_view,
        .imageLayout = db.image_layout,
        .loadOp = db.depth_clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .clearValue =
            vk::ClearValue{.depthStencil = vk::ClearDepthStencilValue{.depth = std::bit_cast<float>(
                                                                          db.clear_value[0])}},
    };
    const vk::RenderingAttachmentInfo stencil_attachment = {
        .imageView = db.image_view,
        .imageLayout = db.image_layout,
        .loadOp = db.stencil_clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .clearValue = vk::ClearValue{.depthStencil =
                                         vk::ClearDepthStencilValue{.stencil = db.clear_value[1]}},
    };

    const vk::RenderingInfo rendering_info = {
        .renderArea =
            {
                .offset = {0, 0},
                .extent = {render_state.width, render_state.height},
            },
        .layerCount = render_state.num_layers,
        .colorAttachmentCount = render_state.num_color_attachments,
        .pColorAttachments = color_attachments.data(),
        .pDepthAttachment = db.has_depth ? &depth_attachment : nullptr,
        .pStencilAttachment = db.has_stencil ? &stencil_attachment : nullptr,
    };

    if (!recording_threaded) {
        current_cmdbuf.beginRendering(rendering_info);
        return;
    }
    // The attachment infos live on this stack frame: the recorded closure keeps copies.
    Record([info = rendering_info, color_attachments, depth_attachment,
            stencil_attachment](vk::CommandBuffer cmdbuf) mutable {
        info.pColorAttachments = color_attachments.data();
        if (info.pDepthAttachment) {
            info.pDepthAttachment = &depth_attachment;
        }
        if (info.pStencilAttachment) {
            info.pStencilAttachment = &stencil_attachment;
        }
        cmdbuf.beginRendering(info);
    });
}

void Scheduler::EndRendering() {
    if (!is_rendering) {
        return;
    }
    is_rendering = false;
    Record([](vk::CommandBuffer cmdbuf) { cmdbuf.endRendering(); });
}

void Scheduler::TraceDirectRecording(void* caller) {
    static const bool enabled = [] {
        const char* env = std::getenv("BB_RECORDER_TRACE");
        return env && env[0] == '1';
    }();
    if (!enabled) {
        return;
    }
    static std::mutex mutex;
    static std::unordered_map<void*, u64> callers;
    static u64 calls;
    std::scoped_lock lk{mutex};
    ++callers[caller];
    if (++calls % 2000) {
        return;
    }
    std::vector<std::pair<u64, void*>> top;
    for (const auto& [address, count] : callers) {
        top.emplace_back(count, address);
    }
    std::ranges::sort(top, std::greater{});
    for (size_t i = 0; i < std::min<size_t>(top.size(), 8); ++i) {
#ifdef _WIN32
        struct { const char* dli_fname; void* dli_fbase; } info{nullptr, nullptr};
#else
        Dl_info info{};
        dladdr(top[i].second, &info);
#endif
        std::printf("Recorder sync caller: %llu x %s+0x%lx\n",
                    static_cast<unsigned long long>(top[i].first),
                    info.dli_fname ? info.dli_fname : "?",
                    static_cast<unsigned long>(reinterpret_cast<uintptr_t>(top[i].second) -
                                               reinterpret_cast<uintptr_t>(info.dli_fbase)));
    }
    callers.clear();
}

std::unique_ptr<RecordChunk> Scheduler::AcquireChunk() {
    std::scoped_lock lk{recorder_mutex};
    if (free_chunks.empty()) {
        return std::make_unique<RecordChunk>();
    }
    auto chunk = std::move(free_chunks.back());
    free_chunks.pop_back();
    return chunk;
}

void Scheduler::SignalAfterHostCopies(std::function<void()> signal) {
    if (!IsRecordingDeferred()) {
        WaitHostCopies();
        signal();
        return;
    }
    // The side queue owns any parallel copies. When both in-order streams
    // are fully retired, the pool can take the signal now. A copy or fence
    // still on the recorder always takes the original sequential route.
    if (Crowd::Mode()=='O') {
        static thread_local Crowd::Retire::Trail<decltype(deferred_signals_done)> trail;
        auto& stat=Crowd::Retire::profile;
        ++stat.num;
        const auto done=deferred_signals_done->load(std::memory_order_acquire);
        const auto issued=deferred_signals_issued.load(std::memory_order_relaxed);
        const auto copied=host_copies_done.load(std::memory_order_acquire);
        if(copied!=host_copies_issued)++stat.queued;
        else if(issued!=done)++stat.waiting;
        else ++stat.empty;
        if(issued>done && issued-done>stat.peak)stat.peak=(unsigned)(issued-done);
        if(Crowd::Test(16384) && trail.MayQueue(deferred_signals_done,issued,done,host_copies_issued,copied)){
            ++stat.issued;
            deferred_signals_issued.fetch_add(1,std::memory_order_relaxed);
            BbCopy::AfterCopies([signal=std::move(signal),done=deferred_signals_done] {
                signal();
                done->fetch_add(1,std::memory_order_release);
            });
            trail.Sent(deferred_signals_done,issued);
            return;
        }
    }
    if (Crowd::Mode()=='H') {
        auto& stat=Crowd::Retire::profile;
        ++stat.num;
        const auto done=deferred_signals_done->load(std::memory_order_acquire);
        const auto issued=deferred_signals_issued.load(std::memory_order_relaxed);
        if (host_copies_done.load(std::memory_order_acquire) != host_copies_issued) {
            ++stat.queued;
        } else if (issued!=done) {
            ++stat.waiting;
        } else {
            ++stat.empty;
            if(Crowd::Test(1024)){
                ++stat.issued;
                deferred_signals_issued.fetch_add(1, std::memory_order_relaxed);
                // AfterCopies flushes the batch under its own lock and respects
                // pending tasks, including an earlier epoch still draining.
                BbCopy::AfterCopies([signal = std::move(signal), done = deferred_signals_done] {
                    signal();
                    done->fetch_add(1, std::memory_order_release);
                });
                return;
            }
        }
        if(issued>done && issued-done>stat.peak)stat.peak=(unsigned)(issued-done);
    }
    BbCopy::FlushBatch();
    deferred_signals_issued.fetch_add(1, std::memory_order_relaxed);
    Record([signal = std::move(signal), done = deferred_signals_done](vk::CommandBuffer) mutable {
        BbCopy::AfterCopies([signal = std::move(signal), done = std::move(done)] {
            signal();
            done->fetch_add(1, std::memory_order_release);
        });
    });
    KickRecording(true);
}

void Scheduler::WaitDeferredSignals() {
    const u64 issued = deferred_signals_issued.load(std::memory_order_relaxed);
    if (deferred_signals_done->load(std::memory_order_acquire) >= issued ||
        BbToggle::Disabled(BbToggle::OrderedGuestWrites)) {
        return;
    }
    BbStats::WaitTimer timer{BbStats::host_copies_wait_ns};
    BbFrameProfile::Scope profile{BbFrameProfile::deferred_wait_ns};
    Crowd::Retire::Timer track(Crowd::Retire::profile.signals);
    if(Crowd::Mode()=='H'||Crowd::Mode()=='O') ++Crowd::Retire::profile.stall;
    KickRecording(true);
    while (deferred_signals_done->load(std::memory_order_acquire) < issued) {
        // Helps the copy threads the signals wait for.
        BbCopy::WaitAsync();
        std::this_thread::yield();
    }
}

void Scheduler::WaitHostCopies() {
    Crowd::Scoped hostCost(Crowd::host);
    Crowd::Retire::Timer track(Crowd::Retire::profile.host);
    if (host_copies_done.load(std::memory_order_acquire) < host_copies_issued) {
        BbStats::WaitTimer timer{BbStats::host_copies_wait_ns};
        BbFrameProfile::Scope profile{BbFrameProfile::host_wait_ns};
        BbStats::host_copy_waits.fetch_add(1, std::memory_order_relaxed);
        KickRecording(true);
        while (host_copies_done.load(std::memory_order_acquire) < host_copies_issued) {
            std::this_thread::yield();
        }
    }
    BbStats::WaitTimer timer{BbStats::copy_threads_wait_ns};
    BbCopy::WaitAsync();
}

void Scheduler::KickRecording(bool force) {
    if (!recording_threaded) {
        return;
    }
    // Callers kick where nobody holds the raw command buffer: deferral resumes.
    direct_mode = false;
    // Batches of tens of KiB keep the queue handoff cheap relative to the work it carries.
    if (!force && full_chunks.empty() && record_chunk->Size() < 32 * 1024) {
        return;
    }
    if (full_chunks.empty() && record_chunk->Empty()) {
        return;
    }
    // bbport: the replacement is taken before the current chunk is handed over, so record_chunk
    // is never null (see RetireChunk). AcquireChunk() takes recorder_mutex itself.
    std::unique_ptr<RecordChunk> next = record_chunk->Empty() ? nullptr : AcquireChunk();
    bool wake;
    {
        std::scoped_lock lk{recorder_mutex};
        for (auto& chunk : full_chunks) {
            recorder_queue.push_back(std::move(chunk));
        }
        if (next) {
            recorder_queue.push_back(std::exchange(record_chunk, std::move(next)));
        }
        wake = recorder_sleeping;
        queued_chunks.store(recorder_queue.size(), std::memory_order_release);
    }
    full_chunks.clear();
    // A busy recorder picks the new chunks up by itself: waking it is a syscall per draw.
    if (wake) {
        recorder_cv.notify_one();
    }
    if (!record_chunk) {
        record_chunk = AcquireChunk();
    }
}

void Scheduler::SyncRecording() {
    Crowd::Scoped waitCost(Crowd::flush);
    if (!recording_threaded) {
        return;
    }
    KickRecording(true);
    Route478::Scope sync478(Route478::Recording,queued_chunks.load(std::memory_order_relaxed),150);
    BbStats::WaitTimer timer{BbStats::sync_recording_ns};
    std::unique_lock lk{recorder_mutex};
    // Explicit submit boundaries only. Other calls (resource changes,
    // teardown, etc.) keep the original non-reentrant wait. Never hold the
    // recorder lock across a fence query, memory access or guest notification.
    if(Ready481::flushing==this && Ready481::completion.owner.load(std::memory_order_acquire)==this){
        while(!recorder_queue.empty() || recorder_busy){
            if(Ready481::completion.due(this)){
                lk.unlock();
                Ready481::completion.visit(this);
                lk.lock();
                if(recorder_queue.empty() && !recorder_busy)break;
            }
            recorder_idle_cv.wait(lk);
        }
        lk.unlock();
        if(Ready481::completion.due(this))Ready481::completion.visit(this);
    }else{
        recorder_idle_cv.wait(lk, [this] { return recorder_queue.empty() && !recorder_busy; });
    }
}

void Scheduler::RecorderThread(std::stop_token stoken) {
    Common::SetCurrentThreadName("bb:VkRecorder");
#ifdef _WIN32
    if (const char* priority=std::getenv("BB_VK_RECORD_PRIORITY"); priority && priority[0]=='1') {
        const BOOL applied=SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        std::printf("Recorder priority: above-normal applied=%u error=%lu\n",
            unsigned(applied != FALSE), applied ? 0ul : GetLastError());
    }
    u64 previous_user=0, previous_kernel=0;
    u32 cpu_sample_chunks=0;
    const auto sample_cpu = [&] {
        FILETIME creation, exit, kernel, user;
        if (GetThreadTimes(GetCurrentThread(), &creation, &exit, &kernel, &user)) {
            const u64 u=(u64(user.dwHighDateTime)<<32 | user.dwLowDateTime)*100;
            const u64 k=(u64(kernel.dwHighDateTime)<<32 | kernel.dwLowDateTime)*100;
            BbFrameProfile::recorder_user_ns.fetch_add(u-previous_user, std::memory_order_relaxed);
            BbFrameProfile::recorder_kernel_ns.fetch_add(k-previous_kernel, std::memory_order_relaxed);
            previous_user=u; previous_kernel=k;
        }
    };
#endif
    while (true) {
        // Spin briefly before sleeping: the next chunk usually follows within microseconds,
        // and a sleeping recorder costs the GPU thread a wake-up syscall per kick. With few
        // hardware threads (Steam Deck: 8) the spin would take time from guest threads.
        static const auto spin_time = std::chrono::microseconds(
            BbThreads::Available() >= 12 ? 200 : 20);
        const auto spin_until = std::chrono::steady_clock::now() + spin_time;
        for (u32 spins = 1; queued_chunks.load(std::memory_order_acquire) == 0; ++spins) {
            __builtin_ia32_pause();
            // The clock is read every 256 pauses, not per iteration.
            if (!(spins & 255) &&
                (stoken.stop_requested() || std::chrono::steady_clock::now() >= spin_until)) {
                break;
            }
        }
        std::unique_ptr<RecordChunk> chunk;
        {
            std::unique_lock lk{recorder_mutex};
            recorder_sleeping = true;
            recorder_cv.wait(lk, stoken, [this] { return !recorder_queue.empty(); });
            recorder_sleeping = false;
            if (recorder_queue.empty()) {
#ifdef _WIN32
                if (BbFaultProfile::Enabled()) sample_cpu();
#endif
                return; // stop requested
            }
            chunk = std::move(recorder_queue.front());
            recorder_queue.pop_front();
            queued_chunks.store(recorder_queue.size(), std::memory_order_release);
            recorder_busy = true;
        }
        // current_cmdbuf only changes after SyncRecording(), which waits for this thread.
        {
            BbFrameProfile::Scope profile{BbFrameProfile::recorder_ns};
            Crowd::Scoped recordCost(Crowd::vk);
            Route478::Scope rec478(Route478::Chunk,0,300);
            chunk->Execute(current_cmdbuf);
        }
#ifdef _WIN32
        // Sample cumulative thread CPU infrequently; unlike the wall scopes this
        // excludes time preempted or blocked, and includes idle-spin/queue work.
        if (BbFaultProfile::Enabled() && (++cpu_sample_chunks % 256 == 0)) sample_cpu();
#endif
        {
            std::scoped_lock lk{recorder_mutex};
            free_chunks.push_back(std::move(chunk));
            recorder_busy = false;
            // Wake the cache owner for a pending CPU request at a completed
            // chunk boundary. With no request, retain the ordinary idle signal.
            if (recorder_queue.empty() || Ready481::completion.due(this)) {
                recorder_idle_cv.notify_all();
            }
        }
    }
}

__attribute__((noinline)) void Scheduler::Flush(SubmitInfo& info) {
    Ready481::FlushScope ordered481{this};
    XsSubmit474::Mark mark474{reinterpret_cast<uintptr_t>(__builtin_return_address(0))-reinterpret_cast<uintptr_t>(&__ImageBase),'I'};
    // When flushing, we only send data to the driver; no waiting is necessary.
    SubmitExecution(info);
}

__attribute__((noinline)) void Scheduler::Flush() {
    Ready481::FlushScope ordered481{this};
    XsSubmit474::Mark mark474{reinterpret_cast<uintptr_t>(__builtin_return_address(0))-reinterpret_cast<uintptr_t>(&__ImageBase),'F'};
    SubmitInfo info{};
    SubmitExecution(info);
}

} // namespace Vulkan (audit item 19)
namespace VideoCore {
extern std::atomic<bool> bb_gc_objects_high; // texture_cache.cpp: memory objects past the pressure mark
}
namespace Vulkan {
// audit 2026-12-05 (item 19): the frame budget of finished deferred operations. All under pending_ops_mutex
// except the per-thread "run everything next" flag that Finish() sets.
namespace {
using BbClock = std::chrono::steady_clock;
bool& BbPopAllNext() {
    static thread_local bool all = false;
    return all;
}
BbClock::time_point bb_pop_window{};
BbClock::duration bb_pop_spent{};
BbClock::time_point bb_pop_backlog_since{};
BbClock::duration bb_pop_longest{};
BbClock::duration bb_pop_backlog_max{};
BbClock::time_point bb_pop_report{};
unsigned bb_pop_longest_ops = 0;
unsigned bb_pop_stops = 0;
} // namespace
static thread_local uintptr_t xs_finish_pc=0;
__attribute__((noinline)) void Scheduler::Finish() {
    XsSubmit474::Mark mark474{reinterpret_cast<uintptr_t>(__builtin_return_address(0))-reinterpret_cast<uintptr_t>(&__ImageBase),'D'};
    // When finishing, we need to wait for the submission to have executed on the device.
    const u64 presubmit_tick = CurrentTick();
    SubmitInfo info{};
    SubmitExecution(info);
    xs_finish_pc=reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    Wait(presubmit_tick);
    xs_finish_pc=0;
    BbPopAllNext() = true; // audit 2026-12-05 (item 19)
}

void Scheduler::WaitSubmitted() {
    const u64 tick = CurrentTick();
    if (tick > 1) {
        Wait(tick - 1);
    }
}

__attribute__((noinline)) void Scheduler::Wait(u64 tick) {
    if (tick >= work_semaphore.CurrentTick()) {
        // Make sure we are not waiting for the current tick without signalling
        XsSubmit474::Mark mark474{reinterpret_cast<uintptr_t>(__builtin_return_address(0))-reinterpret_cast<uintptr_t>(&__ImageBase),'W'};
        SubmitInfo info{};
        SubmitExecution(info);
    }
    BbStats::WaitTimer timer{BbStats::tick_wait_ns};
    if (work_semaphore.IsFree(tick)) return;
    const auto start=std::chrono::steady_clock::now();
    work_semaphore.Wait(tick);
    const auto elapsed=std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now()-start).count();
    if(elapsed>=13000) {
        static thread_local u64 next_log=0;
        const auto now=BbProcessMemory::TickMilliseconds();
        if(now>=next_log) {
            next_log=now+80;
            const auto pc=xs_finish_pc ? xs_finish_pc : reinterpret_cast<uintptr_t>(__builtin_return_address(0));
            std::printf("XsFence tick=%llu wait=%lld finish=%d rva=%llu ticks_ahead=%llu\n",
                (unsigned long long)now,(long long)elapsed,int(xs_finish_pc!=0),
                (unsigned long long)(pc-reinterpret_cast<uintptr_t>(&__ImageBase)),
                (unsigned long long)(work_semaphore.CurrentTick()-tick));
        }
    }
}

void Scheduler::PopPendingOperations() {
    if (num_pending_ops.load(std::memory_order_acquire) == 0) {
        return; // every draw comes here
    }
    std::unique_lock lk(pending_ops_mutex);
    // bbport: this runs on every draw and dispatch. Querying the timeline semaphore is an
    // ioctl, so it is skipped when nothing waits and done once per 32 calls (~0.3 ms; reading
    // the clock per draw instead was itself a hot spot).
    if (pending_ops.empty()) {
        return;
    }
    if (!work_semaphore.IsFree(pending_ops.front().gpu_tick)) {
        if ((++pending_polls & 31) != 0 && !BbToggle::Disabled(BbToggle::PendingPollLimit)) {
            return;
        }
        work_semaphore.Refresh();
    }
    // audit 2026-12-05 (item 19): a frame budget instead of everything at once (see audit_pending.py).
    const auto start = BbClock::now();
    const bool all = BbPopAllNext() || VideoCore::bb_gc_objects_high.load(std::memory_order_relaxed);
    BbPopAllNext() = false;
    if (start - bb_pop_window >= std::chrono::milliseconds(16)) {
        bb_pop_window = start;
        bb_pop_spent = {};
    }
    const auto backlog = bb_pop_backlog_since == BbClock::time_point{} ? BbClock::duration{} : start - bb_pop_backlog_since;
    const auto budget = backlog >= std::chrono::milliseconds(2000) ? std::chrono::duration_cast<BbClock::duration>(std::chrono::hours(1))
                        : backlog >= std::chrono::milliseconds(500) ? std::chrono::duration_cast<BbClock::duration>(std::chrono::milliseconds(8))
                        : std::chrono::duration_cast<BbClock::duration>(std::chrono::milliseconds(3));
    unsigned ran = 0;
    bool stopped = false;
    while (!pending_ops.empty() && work_semaphore.IsFree(pending_ops.front().gpu_tick)) {
        if (!all && ran && bb_pop_spent + (BbClock::now() - start) >= budget) {
            stopped = true;
            break;
        }
        pending_ops.front().callback();
        pending_ops.pop();
        num_pending_ops.fetch_sub(1, std::memory_order_release);
        ++ran;
    }
    const auto spent = BbClock::now() - start;
    bb_pop_spent += spent;
    if (stopped) {
        if (bb_pop_backlog_since == BbClock::time_point{}) {
            bb_pop_backlog_since = start;
        }
        ++bb_pop_stops;
        bb_pop_backlog_max = std::max(bb_pop_backlog_max, backlog);
    } else {
        bb_pop_backlog_since = {};
    }
    if (spent > bb_pop_longest) {
        bb_pop_longest = spent;
        bb_pop_longest_ops = ran;
    }
    if (start - bb_pop_report >= std::chrono::seconds(5) &&
        (bb_pop_stops || bb_pop_longest >= std::chrono::milliseconds(20))) {
        std::printf("Pending GPU operations: longest run %.1f ms (%u ops); %u runs stopped at the frame budget, "
                    "oldest backlog %.0f ms%s\n",
                    std::chrono::duration<double, std::milli>(bb_pop_longest).count(), bb_pop_longest_ops, bb_pop_stops,
                    std::chrono::duration<double, std::milli>(bb_pop_backlog_max).count(), all ? " (now all at once)" : "");
        bb_pop_report = start;
        bb_pop_longest = {};
        bb_pop_longest_ops = 0;
        bb_pop_stops = 0;
        bb_pop_backlog_max = {};
    }
}

void Scheduler::AllocateWorkerCommandBuffers() {
    const vk::CommandBufferBeginInfo begin_info = {
        .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit,
    };

    current_cmdbuf = command_pool.Commit();
    Check<"begin GPU command buffer">(current_cmdbuf.begin(begin_info));

    // Invalidate dynamic state so it gets applied to the new command buffer.
    dynamic_state.Invalidate();

#if TRACY_GPU_ENABLED
    auto* profiler_ctx = instance.GetProfilerContext();
    if (profiler_ctx) {
        static const auto scope_loc =
            GPU_SCOPE_LOCATION("Guest Frame", MarkersPalette::GpuMarkerColor);
        new (profiler_scope) tracy::VkCtxScope{profiler_ctx, &scope_loc, current_cmdbuf, true};
    }
#endif
}

void Scheduler::SubmitExecution(SubmitInfo& info) {
    const auto begin474=XsSubmit474::ns();
    const auto site474=XsSubmit474::current;
    XsUpload402::Timed scope402{XsUpload402::submit_us};
    XsUpload402::submissions.fetch_add(1,std::memory_order_relaxed);
    BbFrameProfile::Scope profile{BbFrameProfile::submit_ns};
    std::scoped_lock lk{submit_mutex};
    const auto lock474=XsSubmit474::ns();
    // In deferred allocation mode the heap owner must finish retiring
    // the current submit's pools BEFORE the semaphore tick advances.
    if(Crowd::Deferred()) SyncRecording();
    const auto first474=XsSubmit474::ns()-lock474;
    const u64 signal_value = work_semaphore.NextTick();

#if TRACY_GPU_ENABLED
    auto* profiler_ctx = instance.GetProfilerContext();
    if (profiler_ctx) {
        profiler_scope->~VkCtxScope();
        TracyVkCollect(profiler_ctx, current_cmdbuf);
    }
#endif

    if (on_submit) {
        on_submit(info);
    }

    EndRendering();
    if (auto* profiler = GpuProfiler::Get(); profiler && profiler->Records(this)) {
        // Until the next submission's first timestamp: mostly the GPU waiting for it.
        profiler->Mark(0x5B317ull, [] { return std::string{"(between submissions: GPU idle)"}; });
    }
    const auto sync474=XsSubmit474::ns();
    SyncRecording();
    const auto copy474=XsSubmit474::ns();
    // Guest memory copies into staging read by this submission (copy threads).
    WaitHostCopies();
    const auto copied474=XsSubmit474::ns();
    if (VideoCore::MapDense(this)) {
#ifdef MemoryBarrier
#undef MemoryBarrier
#endif
        const vk::MemoryBarrier visible{.srcAccessMask=vk::AccessFlagBits::eMemoryWrite,
                                         .dstAccessMask=vk::AccessFlagBits::eHostRead};
        current_cmdbuf.pipelineBarrier(vk::PipelineStageFlagBits::eAllCommands,
            vk::PipelineStageFlagBits::eHost,{},visible,{},{});
    }
    Check<"end GPU command buffer">(current_cmdbuf.end());

    const vk::Semaphore timeline = work_semaphore.Handle();
    info.AddSignal(timeline, signal_value);

    static constexpr std::array<vk::PipelineStageFlags, 2> wait_stage_masks = {
        vk::PipelineStageFlagBits::eAllCommands,
        vk::PipelineStageFlagBits::eColorAttachmentOutput,
    };

    const vk::TimelineSemaphoreSubmitInfo timeline_si = {
        .waitSemaphoreValueCount = info.num_wait_semas,
        .pWaitSemaphoreValues = info.wait_ticks.data(),
        .signalSemaphoreValueCount = info.num_signal_semas,
        .pSignalSemaphoreValues = info.signal_ticks.data(),
    };

    const vk::SubmitInfo submit_info = {
        .pNext = &timeline_si,
        .waitSemaphoreCount = info.num_wait_semas,
        .pWaitSemaphores = info.wait_semas.data(),
        .pWaitDstStageMask = wait_stage_masks.data(),
        .commandBufferCount = 1U,
        .pCommandBuffers = &current_cmdbuf,
        .signalSemaphoreCount = info.num_signal_semas,
        .pSignalSemaphores = info.signal_semas.data(),
    };

    ImGui::Core::TextureManager::Submit();
    const auto queue474=XsSubmit474::ns();
    auto submit_result = [&] {
        XsUpload402::Timed inside402{XsUpload402::queue_us};
        return instance.GetGraphicsQueue().submit(submit_info, info.fence);
    }();
    const auto tail474=XsSubmit474::ns();
    ASSERT_MSG(submit_result != vk::Result::eErrorDeviceLost, "Device lost during submit");

    work_semaphore.Refresh();
    AllocateWorkerCommandBuffers();

    // Apply pending operations
    PopPendingOperations();
    const auto end474=XsSubmit474::ns();
    XsSubmit474::events.push({site474,lock474-begin474,first474+copy474-sync474,
        copied474-copy474,tail474-queue474,end474-tail474,end474-begin474});
}

void Scheduler::PriorityPendingOpsThread(std::stop_token stoken) {
    Common::SetCurrentThreadName("shadPS4:GpuSchedPriorityPendingOpsRunner");

    while (!stoken.stop_requested()) {
        PendingOp op;
        {
            std::unique_lock lk(priority_pending_ops_mutex);
            priority_pending_ops_cv.wait(lk, stoken,
                                         [this] { return !priority_pending_ops.empty(); });
            if (stoken.stop_requested()) {
                break;
            }

            op = std::move(priority_pending_ops.front());
            priority_pending_ops.pop();
        }

        work_semaphore.Wait(op.gpu_tick);
        if (stoken.stop_requested()) {
            break;
        }

        op.callback();
    }
}

void DynamicState::Commit(const Instance& instance, const vk::CommandBuffer& cmdbuf) {
    // A null command buffer only updates the dirty flags, exactly as recording would.
    CommitWith(instance.IsExtendedDynamicStateSupported(), instance.IsDepthBoundsSupported(), instance.IsDynamicColorWriteMaskSupported(),
               instance.IsAttachmentFeedbackLoopLayoutSupported(), [&](auto&& command) {
                   if (cmdbuf) {
                       command(cmdbuf);
                   }
               });
}

} // namespace Vulkan
