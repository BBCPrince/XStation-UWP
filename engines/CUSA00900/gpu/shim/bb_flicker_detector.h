#pragma once
// bbport (Xbox, 2026-10-27): whole-frame flicker detector (diagnostic, cheap).
// Every presented frame is also blitted into a 64x36 RGBA8 image and copied to a host buffer
// (8-slot ring, read back once the present submission's tick is reached, never waited for).
// A frame whose thumbnail differs from both neighbours while the neighbours match each other
// (A-B-A, or A-B-B-A for two frames) is logged with its context and the thumbnails are
// written to BB_GPU_USER_DIR/flicker-<index>.ppm (first 32 events). Camera motion and cuts
// do not produce that pattern; full-screen flashes, black or stale frames do.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vk_mem_alloc.h>

namespace Vulkan::BbFlicker {
constexpr u32 W = 64, H = 36, Cells = W * H, Slots = 8, HudRows = 8;
struct Meta {
    u64 index = 0, tick = 0, draws = 0, ms = 0, ready_tick = 0, flip = 0;
    u64 record_us = 0, app_tick = 0;
    u32 frame_id = 0;
    bool reusing = false, game = false;
};
struct Slot {
    VkBuffer buffer{};
    VmaAllocation alloc{};
    void* map{};
    Meta meta{};
    bool pending = false;
};
struct Thumb {
    std::array<u8, Cells * 3> rgb{};
    std::array<u8, Cells> y{};
    Meta meta{};
};
struct State {
    bool init = false, disabled = false, capture_hitches = false;
    VkImage image{};
    VmaAllocation image_alloc{};
    Slot slots[Slots];
    u32 next = 0;
    int recorded = -1;
    u64 index = 0, last_draws = 0, frames = 0, events = 0, dropped = 0, files = 0;
    u64 last_report_ms = 0;
    std::array<Thumb, 4> hist{};
    u32 hist_count = 0;
};
inline State s;

inline u64 NowMs() {
    return u64(std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
                   .count());
}

inline bool Init(const Instance& instance) {
    s.init = true;
    const char* env = std::getenv("BB_FLICKER_DETECT");
    s.capture_hitches = env && env[0]=='2';
    if (s.capture_hitches) std::puts("Hitch capture: enabled, 16 thumbnails per window, 24 slots");
    if (env && env[0] == '0') {
        s.disabled = true;
        return false;
    }
    const VkImageCreateInfo image_ci{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
        .extent = {W, H, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    const VmaAllocationCreateInfo image_alloc_ci{.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    if (vmaCreateImage(instance.GetAllocator(), &image_ci, &image_alloc_ci, &s.image, &s.image_alloc,
                       nullptr) != VK_SUCCESS) {
        std::printf("Flicker detector: image creation failed, disabled\n");
        s.disabled = true;
        return false;
    }
    for (auto& slot : s.slots) {
        const VkBufferCreateInfo buffer_ci{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                           .size = VkDeviceSize(Cells) * 4,
                                           .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        const VmaAllocationCreateInfo alloc_ci{
            .flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT,
            .usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST};
        VmaAllocationInfo info{};
        if (vmaCreateBuffer(instance.GetAllocator(), &buffer_ci, &alloc_ci, &slot.buffer, &slot.alloc,
                            &info) != VK_SUCCESS ||
            !info.pMappedData) {
            std::printf("Flicker detector: buffer creation failed, disabled\n");
            s.disabled = true;
            return false;
        }
        slot.map = info.pMappedData;
    }
    std::printf("Flicker detector: on (%ux%u thumbnails, %u-slot readback ring)\n", W, H, Slots);
    return true;
}

inline double Diff(const Thumb& a, const Thumb& b, u32 row0, u32 row1) {
    u64 sum = 0;
    for (u32 i = row0 * W; i < row1 * W; ++i) {
        sum += u32(std::abs(int(a.y[i]) - int(b.y[i])));
    }
    return double(sum) / double((row1 - row0) * W);
}
inline double Mean(const Thumb& a) {
    u64 sum = 0;
    for (u8 v : a.y) sum += v;
    return double(sum) / Cells;
}
inline u32 MaxDiff(const Thumb& a, const Thumb& b) {
    u32 m = 0;
    for (u32 i = 0; i < Cells; ++i) m = std::max<u32>(m, u32(std::abs(int(a.y[i]) - int(b.y[i]))));
    return m;
}

// Diagnostic mode 2. A spike may affect several frames or occur while the
// camera is turning. Save seven preceding thumbnails and eight following
// ones without requiring a return to the earlier view. The existing log
// writer consumes the bounded queue. No file operations on the presenter.
constexpr u32 History = 16, Pre = 7, SavedSlots = 24, Queue = 8;
// Capture both outcomes of a known first-use transfer. A timestamped
// frame can be normal and still needs to be saved for comparison.
inline std::array<std::atomic<u64>,256> mesh_ticks{};
inline void MarkMesh(u64 tick) {
    mesh_ticks[tick % mesh_ticks.size()].store(tick,std::memory_order_release);
}
inline bool MeshBetween(u64 lo,u64 hi) {
    if (!lo || hi<=lo || hi-lo>mesh_ticks.size()) return false;
    for (u64 i=lo+1;i<=hi;++i)
        if (mesh_ticks[i%mesh_ticks.size()].load(std::memory_order_acquire)==i) return true;
    return false;
}
struct Capture {
    std::array<Thumb,History> sequence;
    u64 serial, gap_us;
    u32 reason;
};
struct CaptureRing {
    std::array<Thumb,History> history;
    std::array<Capture,Queue> queue;
    std::atomic<u32> head{0}, tail{0};
    u64 seen=0, serial=0, last=0, last_gap=0, missed=0;
    u32 reported=0;
};
inline CaptureRing captures{};

// An isolated flash during a pan can have very different pixels before
// and after. Compare 4x4 block means below the top HUD row. Only queue a
// review candidate when both transitions dominate the background motion.
inline bool MovingFlash(const Thumb& a, const Thumb& b, const Thumb& c) {
    static_assert(W%4==0 && H%4==0);
    u32 ab=0, bc=0, ac=0;
    for (u32 y=4; y<H; y+=4) for (u32 x=0; x<W; x+=4) {
        int sa=0,sb=0,sc=0;
        for (u32 dy=0; dy<4; ++dy) for (u32 dx=0; dx<4; ++dx) {
            const auto i=(y+dy)*W+x+dx;
            sa+=a.y[i]; sb+=b.y[i]; sc+=c.y[i];
        }
        ab+=std::abs(sa-sb); bc+=std::abs(sb-sc); ac+=std::abs(sa-sc);
    }
    return ab+bc>=ac+16u*W*(H-4) && std::min(ab,bc)>=2u*ac;
}

inline void Collect(const Thumb& t, bool outlier) {
    auto& q=captures;
    q.history[q.seen++ % History]=t;
    q.reported=((q.reported<<1) | u32(outlier)) & 0xffffu;
    if (q.seen<History) return;
    const auto at=[&](u32 i)->const Thumb& {return q.history[(q.seen+i)%History];};
    const Thumb& cur=at(Pre);
    const Thumb& prev=at(Pre-1);
    const u64 gap=cur.meta.record_us-prev.meta.record_us;
    const bool original=(q.reported & ((1u<<7)|(1u<<6)))!=0;
    const bool gameplay=std::max({cur.meta.draws,prev.meta.draws,at(Pre+1).meta.draws})>=200;
    const bool slow=gameplay && gap>=32000;
    const double delta=gameplay ? Diff(cur,prev,HudRows,H) : 0.0;
    const bool jump=delta>=17.0;
    const bool flash=delta>=5.0 && MovingFlash(prev,cur,at(Pre+1));
    const bool mesh=gameplay && MeshBetween(prev.meta.ready_tick,cur.meta.ready_tick);
    if (!original && !slow && !jump && !flash && !mesh) return;
    // De-duplicate adjacent triggers, but always keep a newly severe gap.
    if (q.last && q.seen-q.last<=6 && !(slow && gap>q.last_gap+15000)) return;
    const u32 w=q.head.load(std::memory_order_relaxed);
    if (w-q.tail.load(std::memory_order_acquire)>=Queue) { ++q.missed; return; }
    Capture& packet=q.queue[w%Queue];
    for (u32 i=0;i<History;++i) packet.sequence[i]=at(i);
    packet.serial=++q.serial;
    packet.gap_us=gap;
    packet.reason=u32(slow)|u32(jump)*2|u32(original)*4|u32(flash)*8|u32(mesh)*16;
    q.last=q.seen;
    q.last_gap=gap;
    q.head.store(w+1,std::memory_order_release);
}
inline bool StoreCapture(const char* dir, const Capture& packet, unsigned id) {
    char file[1024];
    if (!dir || !*dir || std::snprintf(file,sizeof(file),"%s/hitch-%02u.ppm",dir,id)>=int(sizeof(file))) return false;
    FILE* image=std::fopen(file,"wb");
    if (!image) return false;
    bool ok=std::fprintf(image,"P6\n%u %u\n255\n",4*W,4*H)>0;
    for (u32 r=0;r<4;++r) for (u32 y=0;y<H;++y) for (u32 c=0;c<4;++c) {
        const auto& frame=packet.sequence[r*4+c];
        ok=ok && std::fwrite(frame.rgb.data()+y*W*3,1,W*3,image)==W*3;
    }
    if (std::fclose(image)!=0 || !ok) return false;
    std::snprintf(file,sizeof(file),"%s/hitch-%02u.csv",dir,id);
    FILE* csv=std::fopen(file,"wb");
    if (!csv) return false;
    ok=std::fprintf(csv,"serial,slot,trigger,frame,app_tick_ms,record_us,gap_us,draws,frame_id,game,reused,ready_tick,submit_tick,scene_delta,hud_delta\n")>0;
    for (u32 i=0;i<History;++i) {
        const auto& cur=packet.sequence[i];
        const auto& prev=packet.sequence[i ? i-1 : i];
        const auto& m=cur.meta;
        ok=ok && std::fprintf(csv,"%llu,%u,%u,%llu,%llu,%llu,%llu,%llu,%u,%u,%u,%llu,%llu,%.2f,%.2f\n",
            (unsigned long long)packet.serial,i,i==Pre ? packet.reason : 0u,
            (unsigned long long)m.index,(unsigned long long)m.app_tick,(unsigned long long)m.record_us,
            (unsigned long long)(m.record_us-prev.meta.record_us),(unsigned long long)m.draws,
            m.frame_id,unsigned(m.game),unsigned(m.reusing),(unsigned long long)m.ready_tick,
            (unsigned long long)m.tick,Diff(cur,prev,HudRows,H),Diff(cur,prev,0,HudRows))>0;
    }
    return std::fclose(csv)==0 && ok;
}
inline void DrainCaptures() {
    auto& q=captures;
    u32 r=q.tail.load(std::memory_order_relaxed);
    const u32 end=q.head.load(std::memory_order_acquire);
    while (r!=end) {
        const auto& packet=q.queue[r%Queue];
        const auto& m=packet.sequence[Pre].meta;
        const unsigned id=unsigned((packet.serial-1)%SavedSlots);
        const bool ok=StoreCapture(std::getenv("BB_GPU_USER_DIR"),packet,id);
        std::printf("Hitch capture: %s slot=%02u serial=%llu reason=%u frame=%llu gap_us=%llu tick=%llu record_us=%llu\n",
                    ok ? "saved" : "failed",id,(unsigned long long)packet.serial,packet.reason,
                    (unsigned long long)m.index,(unsigned long long)packet.gap_us,
                    (unsigned long long)m.app_tick,(unsigned long long)m.record_us);
        q.tail.store(++r,std::memory_order_release);
    }
}
inline void WritePpm(const Thumb* const* thumbs, u32 count, u64 index) {
    const char* dir = std::getenv("BB_GPU_USER_DIR");
    if (!dir || !*dir || s.files >= 32) return;
    char path[1024];
    std::snprintf(path, sizeof(path), "%s/flicker-%llu.ppm", dir, (unsigned long long)index);
    FILE* f = std::fopen(path, "wb");
    if (!f) return;
    ++s.files;
    std::fprintf(f, "P6\n%u %u\n255\n", W * count, H);
    for (u32 y = 0; y < H; ++y) {
        for (u32 t = 0; t < count; ++t) {
            std::fwrite(thumbs[t]->rgb.data() + y * W * 3, 1, W * 3, f);
        }
    }
    std::fclose(f);
}

inline void Report(const char* kind, const Thumb* const* t, u32 count, u32 first_odd, u32 odd) {
    const Thumb& a = *t[0];
    const Thumb& b = *t[first_odd];
    const Thumb& z = *t[count - 1];
    ++s.events;
    std::printf("Flicker detector: %s outlier frame #%llu (+%u): mean luma %.1f -> %.1f -> %.1f; "
                "diff in %.1f out %.1f across %.1f (max cell %u); HUD rows %.1f scene rows %.1f; "
                "draws %llu/%llu/%llu; reusing %d game %d frame id %u ready tick %llu present tick %llu; "
                "t=%llu ms\n",
                kind, (unsigned long long)b.meta.index, odd, Mean(a), Mean(b), Mean(z),
                Diff(a, b, 0, H), Diff(*t[first_odd + odd - 1], z, 0, H), Diff(a, z, 0, H),
                MaxDiff(a, b), Diff(a, b, 0, HudRows), Diff(a, b, HudRows, H),
                (unsigned long long)a.meta.draws, (unsigned long long)b.meta.draws,
                (unsigned long long)z.meta.draws, int(b.meta.reusing), int(b.meta.game),
                b.meta.frame_id, (unsigned long long)b.meta.ready_tick,
                (unsigned long long)b.meta.tick, (unsigned long long)b.meta.ms);
    if (!s.capture_hitches) WritePpm(t, count, b.meta.index);
}

inline void Analyze() {
    constexpr double T = 8.0;
    const u32 n = std::min<u32>(s.hist_count, 4);
    const auto at = [&](u32 back) -> const Thumb& { return s.hist[(s.hist_count - 1 - back) % 4]; };
    if (n >= 3) {
        const Thumb* t[3] = {&at(2), &at(1), &at(0)};
        const double ab = Diff(*t[0], *t[1], 0, H), bc = Diff(*t[1], *t[2], 0, H),
                     ac = Diff(*t[0], *t[2], 0, H);
        if (ab >= T && bc >= T && ac * 3 <= std::min(ab, bc)) {
            Report("single", t, 3, 1, 1);
            return;
        }
    }
    if (n >= 4) {
        const Thumb* t[4] = {&at(3), &at(2), &at(1), &at(0)};
        const double ab = Diff(*t[0], *t[1], 0, H), bc = Diff(*t[1], *t[2], 0, H),
                     cd = Diff(*t[2], *t[3], 0, H), ad = Diff(*t[0], *t[3], 0, H);
        if (ab >= T && cd >= T && bc * 3 <= std::min(ab, cd) && ad * 3 <= std::min(ab, cd)) {
            Report("double", t, 4, 1, 2);
        }
    }
}

inline void Process(Slot& slot, const Instance& instance) {
    vmaInvalidateAllocation(instance.GetAllocator(), slot.alloc, 0, VK_WHOLE_SIZE);
    Thumb& t = s.hist[s.hist_count % 4];
    const u8* p = static_cast<const u8*>(slot.map);
    for (u32 i = 0; i < Cells; ++i) {
        const u8 r = p[i * 4], g = p[i * 4 + 1], b = p[i * 4 + 2];
        t.rgb[i * 3] = r;
        t.rgb[i * 3 + 1] = g;
        t.rgb[i * 3 + 2] = b;
        t.y[i] = u8((54u * r + 183u * g + 19u * b) >> 8);
    }
    t.meta = slot.meta;
    ++s.hist_count;
    ++s.frames;
    const u64 previous_events=s.events;
    Analyze();
    if (s.capture_hitches) Collect(t,previous_events!=s.events);
}

inline void Poll(Scheduler& scheduler, const Instance& instance) {
    scheduler.GetWorkSemaphore()->Refresh();
    while (true) {
        Slot* oldest = nullptr;
        for (auto& slot : s.slots) {
            if (slot.pending && (!oldest || slot.meta.index < oldest->meta.index)) oldest = &slot;
        }
        if (!oldest || !scheduler.GetWorkSemaphore()->IsFree(oldest->meta.tick)) break;
        Process(*oldest, instance);
        oldest->pending = false;
    }
    const u64 now = NowMs();
    if (now - s.last_report_ms >= 10000) {
        s.last_report_ms = now;
        if (s.capture_hitches)
            std::printf("Hitch capture: queued=%llu missed=%llu\n",
                        (unsigned long long)captures.serial,(unsigned long long)captures.missed);
        std::printf("Flicker detector: %llu frames analysed, %llu outliers, %llu not sampled\n",
                    (unsigned long long)s.frames, (unsigned long long)s.events,
                    (unsigned long long)s.dropped);
    }
}

/// In the present command buffer, after the frame image (TransferSrcOptimal) was blitted.
inline void Record(const Instance& instance, Scheduler& scheduler, vk::CommandBuffer cmdbuf,
                   vk::Image src, u32 width, u32 height, bool reusing, bool game, u32 frame_id,
                   u64 ready_tick) {
    if (!s.init && !Init(instance)) return;
    if (s.disabled) return;
    Poll(scheduler, instance);
    Slot& slot = s.slots[s.next];
    const u64 draws = BbStats::draws.load(std::memory_order_relaxed);
    if (slot.pending) {
        ++s.dropped;
        s.last_draws = draws;
        return;
    }
    const vk::ImageSubresourceRange range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};
    const vk::ImageMemoryBarrier to_dst{
        .srcAccessMask = vk::AccessFlagBits::eTransferRead,
        .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eTransferDstOptimal,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = vk::Image{s.image},
        .subresourceRange = range,
    };
    cmdbuf.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eTransfer,
                           {}, {}, {}, to_dst);
    const vk::ImageBlit blit{
        .srcSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .srcOffsets = std::array{vk::Offset3D{0, 0, 0}, vk::Offset3D{s32(width), s32(height), 1}},
        .dstSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
        .dstOffsets = std::array{vk::Offset3D{0, 0, 0}, vk::Offset3D{s32(W), s32(H), 1}},
    };
    cmdbuf.blitImage(src, vk::ImageLayout::eTransferSrcOptimal, vk::Image{s.image},
                     vk::ImageLayout::eTransferDstOptimal, blit, vk::Filter::eLinear);
    const vk::ImageMemoryBarrier to_src{
        .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
        .dstAccessMask = vk::AccessFlagBits::eTransferRead,
        .oldLayout = vk::ImageLayout::eTransferDstOptimal,
        .newLayout = vk::ImageLayout::eTransferSrcOptimal,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = vk::Image{s.image},
        .subresourceRange = range,
    };
    cmdbuf.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eTransfer,
                           {}, {}, {}, to_src);
    cmdbuf.copyImageToBuffer(vk::Image{s.image}, vk::ImageLayout::eTransferSrcOptimal,
                             vk::Buffer{slot.buffer},
                             vk::BufferImageCopy{.imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                                                 .imageExtent = {W, H, 1}});
    const vk::BufferMemoryBarrier to_host{.srcAccessMask = vk::AccessFlagBits::eTransferWrite,
                                          .dstAccessMask = vk::AccessFlagBits::eHostRead,
                                          .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                          .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                          .buffer = vk::Buffer{slot.buffer},
                                          .offset = 0,
                                          .size = VK_WHOLE_SIZE};
    cmdbuf.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eHost, {},
                           {}, to_host, {});
    slot.meta = {};
    slot.meta.index = ++s.index;
    slot.meta.draws = draws - s.last_draws;
    s.last_draws = draws;
    slot.meta.ms = NowMs();
    if (s.capture_hitches) {
        slot.meta.record_us=std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        slot.meta.app_tick=BbProcessMemory::TickMilliseconds();
    }
    slot.meta.ready_tick = ready_tick;
    slot.meta.frame_id = frame_id;
    slot.meta.reusing = reusing;
    slot.meta.game = game;
    s.recorded = int(s.next);
    s.next = (s.next + 1) % Slots;
}

/// Right before the present submission: the tick it signals.
inline void Submitted(u64 tick) {
    if (s.recorded < 0) return;
    s.slots[s.recorded].meta.tick = tick;
    s.slots[s.recorded].pending = true;
    s.recorded = -1;
}
} // namespace Vulkan::BbFlicker
