#include "first480.h"
#include "batch402.h"
#include "upload471.h"
#include <chrono>
#include "bbport_process_memory.h"
#include "clear396.h"
// SPDX-FileCopyrightText: Copyright 2025 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <boost/container/small_vector.hpp>
#include <unordered_set>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>
#include "bbport_toggles.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_gpu_profiler.h"
#include "video_core/renderer_vulkan/vk_scene_resolution.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/blit_helper.h"
#include "video_core/texture_cache/image.h"

#include <vulkan/vulkan_format_traits.hpp>

#include <chrono>
extern "C" __declspec(dllimport) unsigned long long __stdcall GetTickCount64();
namespace VideoCore {void NoteMappedWrite(const Vulkan::Scheduler*,const Buffer*,u64,u64);}
namespace Vulkan {
namespace RowUpload {
struct Counts {
    u64 attempts=0, dispatch=0, aliased=0, rows=0, saved=0, bytes=0, time=0, max=0, calls=0, rejects=0;
};
static thread_local Counts counts;
int Mode() {
    static const int value=[] {
        const auto* dir=std::getenv("BB_GPU_USER_DIR");
        int mode=1;
        if (dir) {
            const auto file=std::string(dir)+"\\row-upload-test.txt";
            if (auto* f=std::fopen(file.c_str(),"rb")) {
                const int c=std::fgetc(f);
                std::fclose(f);
                if(c>='0' && c<='3')mode=c-'0';
            }
        }
        std::printf("Texture row compute: mode=%d\n",mode);
        return mode;
    }();
    return value;
}
static void Publish(){
    if (!(Mode()&2))return;
    static thread_local auto previous=GetTickCount64();
    const auto now=GetTickCount64();
    if (now-previous<500)return;
    auto& c=counts;
    std::printf("Rows %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu\n",
        previous,now,c.attempts,c.dispatch,c.aliased,c.rows,c.saved,c.bytes,c.calls,c.time,c.max,c.rejects);
    previous=now;c={};
}

void Note(u32 rows, u32 saved, u64 padding) {
    Publish();
    ++counts.dispatch;
    counts.rows += rows;
    counts.saved += saved;
    counts.bytes += padding;
}
}


static vk::ImageType ConvertImageType(AmdGpu::ImageType type) noexcept {
    switch (type) {
    case AmdGpu::ImageType::Color1D:
    case AmdGpu::ImageType::Color1DArray:
        return vk::ImageType::e1D;
    case AmdGpu::ImageType::Color2D:
    case AmdGpu::ImageType::Color2DMsaa:
    case AmdGpu::ImageType::Color2DArray:
        return vk::ImageType::e2D;
    case AmdGpu::ImageType::Color3D:
        return vk::ImageType::e3D;
    default:
        UNREACHABLE_MSG("Unexpected image type {}", u32(type));
    }
}

static std::pair<u32, u32> SanitizeCopyLayers(const VideoCore::ImageInfo& src_info,
                                              const VideoCore::ImageInfo& dst_info,
                                              const u32 depth) {
    const auto vk_src_type = ConvertImageType(src_info.type);
    const auto vk_dst_type = ConvertImageType(dst_info.type);

    u32 src_layers = src_info.resources.layers;
    u32 dst_layers = dst_info.resources.layers;

    // 3D images can only use 1 layer.
    if (vk_src_type == vk::ImageType::e3D && src_layers != 1) {
        LOG_WARNING(Render_Vulkan, "Coercing copy 3D source layers {} to 1.", src_layers);
        src_layers = 1;
    }
    if (vk_dst_type == vk::ImageType::e3D && dst_layers != 1) {
        LOG_WARNING(Render_Vulkan, "Coercing copy 3D destination layers {} to 1.", dst_layers);
        dst_layers = 1;
    }

    // If the image type is equal, layer count must match. Take the minimum of both.
    if (vk_src_type == vk_dst_type) {
        if (src_layers != dst_layers) {
            LOG_WARNING(Render_Vulkan,
                        "Coercing copy source layers {} and destination layers {} to minimum.",
                        src_layers, dst_layers);
            src_layers = dst_layers = std::min(src_layers, dst_layers);
        }
    } else {
        // For 2D <-> 3D copies, 2D layer count must equal 3D depth.
        if (vk_src_type == vk::ImageType::e2D && vk_dst_type == vk::ImageType::e3D &&
            src_layers != depth) {
            LOG_WARNING(Render_Vulkan,
                        "Coercing copy 2D source layers {} to 3D destination depth {}", src_layers,
                        depth);
            src_layers = depth;
        }
        if (vk_src_type == vk::ImageType::e3D && vk_dst_type == vk::ImageType::e2D &&
            dst_layers != depth) {
            LOG_WARNING(Render_Vulkan,
                        "Coercing copy 2D destination layers {} to 3D source depth {}", dst_layers,
                        depth);
            dst_layers = depth;
        }
    }

    return std::make_pair(src_layers, dst_layers);
}

static u32 BufferImageCopySize(const vk::BufferImageCopy& copy, const vk::Format pixel_format) {
    const u32 row_length = copy.bufferRowLength ? copy.bufferRowLength : copy.imageExtent.width;
    const u32 height = copy.bufferImageHeight ? copy.bufferImageHeight : copy.imageExtent.height;

    const auto block = vk::blockExtent(pixel_format);
    const u32 block_size = vk::blockSize(pixel_format);
    const u32 row_pitch = (row_length / block[0]) * block_size;
    const u32 slice_pitch = (height / block[1]) * row_pitch;

    const u32 width_in_blocks = (copy.imageExtent.width + block[0] - 1) / block[0];
    const u32 height_in_blocks = (copy.imageExtent.height + block[1] - 1) / block[1];
    const u32 num_slices = copy.imageExtent.depth * copy.imageSubresource.layerCount;

    return (num_slices - 1) * slice_pitch + (height_in_blocks - 1) * row_pitch +
           width_in_blocks * block_size;
}

Runtime::Runtime(const Instance& instance_, Scheduler& scheduler_)
    : instance{instance_}, scheduler{scheduler_}, staging_pool{instance_, scheduler_} {
    blit_helper = std::make_unique<VideoCore::BlitHelper>(instance, scheduler);
    if (const char* value = std::getenv("BB_UPLOAD_SUBMIT_MB")) {
        upload_submit_bytes = std::strtoull(value, nullptr, 10) * 1_MB;
    }

    memory_barrier.dstStageMask = vk::PipelineStageFlagBits2::eAllCommands;
    memory_barrier.dstAccessMask =
        vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite;
}

void Runtime::TickFrame() {
    staging_pool.TickFrame();
    XsUpload471::stats.report(BbProcessMemory::TickMilliseconds());
}

void Runtime::CopyBuffer(const VideoCore::Buffer* src, const VideoCore::Buffer* dst,
                         std::span<const vk::BufferCopy> copies) {
    scheduler.EndRendering();

    // bbport: many regions (HLE copy shaders) are tracked as one bounding range per buffer:
    // conservative for barriers, and two tree lookups instead of two per region.
    const bool bounded = copies.size() > 4;
    u64 src_min = ~0ULL, src_max = 0, dst_min = ~0ULL, dst_max = 0;
    if (bounded) {
        for (const auto& copy : copies) {
            src_min = std::min<u64>(src_min, copy.srcOffset);
            src_max = std::max<u64>(src_max, copy.srcOffset + copy.size);
            dst_min = std::min<u64>(dst_min, copy.dstOffset);
            dst_max = std::max<u64>(dst_max, copy.dstOffset + copy.size);
        }
    }

    bool needs_flush{};
    if (bounded) {
        needs_flush = IsBufferAccessed(src, src_min, src_max - src_min) ||
                      IsBufferAccessed(dst, dst_min, dst_max - dst_min, true);
    } else {
        for (const auto& copy : copies) {
            needs_flush |= IsBufferAccessed(src, copy.srcOffset, copy.size);
            needs_flush |= IsBufferAccessed(dst, copy.dstOffset, copy.size, true);
        }
    }
    if (needs_flush) {
        FlushBarriers();
    }

    scheduler.Record([src_handle = src->Handle(), dst_handle = dst->Handle(),
                      regions = scheduler.RecordData(copies)](vk::CommandBuffer cmdbuf) {
        cmdbuf.copyBuffer(src_handle, dst_handle, regions.size(), regions.data());
    });

    if (bounded) {
        AccessBuffer(src, src_min, src_max - src_min, vk::PipelineStageFlagBits2::eCopy,
                     vk::AccessFlagBits2::eTransferRead);
        AccessBuffer(dst, dst_min, dst_max - dst_min, vk::PipelineStageFlagBits2::eCopy,
                     vk::AccessFlagBits2::eTransferWrite);
        return;
    }
    for (const auto& copy : copies) {
        AccessBuffer(src, copy.srcOffset, copy.size, vk::PipelineStageFlagBits2::eCopy,
                     vk::AccessFlagBits2::eTransferRead);
        AccessBuffer(dst, copy.dstOffset, copy.size, vk::PipelineStageFlagBits2::eCopy,
                     vk::AccessFlagBits2::eTransferWrite);
    }
}

void Runtime::FillBuffer(const VideoCore::Buffer* dst, u64 offset, u64 size, u32 value) {
    // Dozen maps a fresh upload allocation on the recorder for vkCmdFillBuffer.
    // Reuse the same mapped staging ring as the other renderer uploads. A
    // four-byte reset now costs four bytes, regardless of driver block size.
    ASSERT(dst && offset <= dst->SizeBytes());
    if (size == VK_WHOLE_SIZE) size = (dst->SizeBytes() - offset) & ~u64{3};
    ASSERT((offset | size) % 4 == 0 && size <= dst->SizeBytes() - offset);
    if (!size) return;
    const u64 pattern = XsClear::PatternSize(size);
    const auto upload = staging_pool.Request(pattern, VideoCore::MemoryType::HostUncached, 4);
    ASSERT_MSG(upload.mapped && upload.buffer != dst && upload.size >= pattern,
               "Fill requires an independent mapped upload region");
    XsClear::Write(upload.mapped, pattern, value);
    upload.Flush();
    // CopyBuffer copies the regions into the recording arena and orders both
    // buffers with its normal transfer barriers. No staging pointer escapes.
    XsClear::Send<vk::BufferCopy>(upload.offset, offset, size,
        [&](const vk::BufferCopy* c, unsigned n) { CopyBuffer(upload.buffer, dst, {c, n}); });
}

void Runtime::InlineData(VideoCore::Buffer* dst, u64 offset, u32 value) {
    FillBuffer(dst, offset, sizeof(value), value);
}

bool Runtime::Transit(VideoCore::Image* image, vk::ImageLayout dst_layout,
                      vk::PipelineStageFlags2 dst_stage, vk::AccessFlags2 dst_access,
                      std::optional<VideoCore::SubresourceRange> subres_range) {
    BeforeImageAccess();
    if (scene_targets) scene_targets->NativeAccess(*image, dst_access);
    const size_t prev_num_barriers = static_cast<size_t>(image_barriers.size());
    image->GetBarriers(image_barriers, dst_layout, dst_access, dst_stage, subres_range);
    return image_barriers.size() != prev_num_barriers;
}

Runtime::TransferMark::TransferMark(Runtime& runtime, const char* what,
                                    const VideoCore::Image& image) {
    profiler = GpuProfiler::Get();
    if (!profiler || !profiler->Records(&runtime.scheduler)) {
        profiler = nullptr;
        return;
    }
    resume = profiler->Current();
    const auto& info = image.info;
    const u64 key = (u64(reinterpret_cast<uintptr_t>(what)) << 20) ^
                    (u64(info.pixel_format) << 40) ^ (u64(info.size.width) << 16) ^
                    info.size.height ^ 0x7A5Full;
    profiler->Mark(key, [&] {
        return fmt::format("{} {} {}x{}", what, vk::to_string(info.pixel_format),
                           info.size.width, info.size.height);
    });
}

Runtime::TransferMark::~TransferMark() {
    if (profiler && resume) {
        profiler->Resume(resume);
    }
}

void Runtime::UploadImage(VideoCore::Image* dst, const VideoCore::Buffer* src,
                          std::span<const vk::BufferImageCopy> upload_copies) {
    SetBackingSamples(dst, dst->info.num_samples, false);
    scheduler.EndRendering();
    const TransferMark mark{*this, "image upload", *dst};
    // Only the first complete transfer into this UID may replace zeroes.
    // Any partial upload, view or earlier access makes the clear mandatory.
    u64 ticket480=0;
    if(dst->info.props.is_block && First480::available(dst->image_uid)){
        const auto& ci=dst->backing->image.image_ci;
        const auto& state=dst->backing->state;
        if(!dst->usage.storage && !dst->usage.render_target && !dst->usage.depth_target &&
           !dst->usage.vo_surface && !dst->scene_proxy && !dst->binding.is_target &&
           False(dst->flags & VideoCore::ImageFlagBits::GpuModified) &&
           dst->backing_images.size()==1 && dst->backing->image_view_ids.empty() &&
           dst->backing->subresource_states.empty() &&
           state.layout==vk::ImageLayout::eTransferDstOptimal &&
           state.access_mask==vk::AccessFlagBits2::eTransferWrite &&
           state.pl_stage==vk::PipelineStageFlagBits2::eAllTransfer &&
           ci.arrayLayers==1 && ci.samples==vk::SampleCountFlagBits::e1 &&
           ci.imageType==vk::ImageType::e2D && ci.extent.depth==1 &&
           ci.format>=vk::Format::eBc1RgbUnormBlock && ci.format<=vk::Format::eBc7SrgbBlock &&
           First480::full(upload_copies,ci.extent.width,ci.extent.height,ci.mipLevels,
                          vk::blockSize(ci.format),src->SizeBytes()) &&
           First480::claim(dst->image_uid))
            ticket480=dst->image_uid;
    }

    bool needs_flush =
        Transit(dst, vk::ImageLayout::eTransferDstOptimal, vk::PipelineStageFlagBits2::eCopy,
                vk::AccessFlagBits2::eTransferWrite);
    for (const auto& copy : upload_copies) {
        const auto copy_size = BufferImageCopySize(copy, dst->info.pixel_format);
        needs_flush |= IsBufferAccessed(src, copy.bufferOffset, copy_size);
    }
    if (needs_flush) {
        FlushBarriers();
    }

    const bool measure = RowUpload::Mode() & 2;
    if (measure) {
        RowUpload::Publish();
        ++RowUpload::counts.attempts;
    }
    scheduler.Record([measure, src_handle = src->Handle(), image = dst->GetImage(),
                      regions = scheduler.RecordData(upload_copies)](vk::CommandBuffer cmdbuf) {
        using Clock = std::chrono::steady_clock;
        const auto start = measure ? Clock::now() : Clock::time_point{};
        cmdbuf.copyBufferToImage(src_handle, image, vk::ImageLayout::eTransferDstOptimal,
                                 regions.size(), regions.data());
        if (measure) {
            const u64 ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
            RowUpload::Publish();
            auto& c = RowUpload::counts;
            ++c.calls;
            c.time += ns;
            c.max = std::max(c.max, ns);
        }
    });

    // If recording already reached the clear, commit loses the race and
    // leaves the old behavior intact. Never cancel before the copy is queued.
    if(ticket480)First480::commit(ticket480);
    for (const auto& copy : upload_copies) {
        const auto copy_size = BufferImageCopySize(copy, dst->info.pixel_format);
        AccessBuffer(src, copy.bufferOffset, copy_size, vk::PipelineStageFlagBits2::eCopy,
                     vk::AccessFlagBits2::eTransferRead);
    }

    dst->flags &= ~VideoCore::ImageFlagBits::Dirty;
}

void Runtime::LimitUploadBatch() {
    if (!upload_submit_bytes) return;
    struct RecentBatch {
        const Runtime* owner{};
        u64 tick{}, pressure{}, until{};
        u32 extra{};
        unsigned long long deferred{}, sends{}, flush_us{}, reclaim_us{}, checks{}, last_report{};
    };
    static thread_local RecentBatch batch;
    const u64 before_pressure=staging_pool.UploadPressureBytes();
    if (before_pressure<=upload_submit_bytes) {
        batch.owner=nullptr;
        return;
    }
    using Clock = std::chrono::steady_clock;
    const auto start=Clock::now();
    const auto now=u64(std::chrono::duration_cast<std::chrono::microseconds>(start.time_since_epoch()).count());
    // The first soft submission leaves staging blocks counted until the GPU
    // retires them. Do not resubmit each following image against that same
    // allocation. No lifetime or order change: only this optional flush moves.
    // 32 MiB is the soft target, but the 16 MiB rings routinely hold
    // one extra block during normal rendering. A frame submission will
    // complete these copies. Keep all high-pressure checks intact.
    if (upload_submit_bytes==32_MB && before_pressure<=48_MB) {
        const auto app=BbProcessMemory::Get();
        if (XsUpload402::Join(upload_submit_bytes,before_pressure,app.available_commit,app.app_info_valid)) {
            if(app.available_commit<768_MB)
                XsUpload402::joined.fetch_add(1,std::memory_order_relaxed);
            ++batch.deferred;
            batch.owner=nullptr;
            if (now>batch.last_report+1000000) {
                if (batch.last_report)
                    std::printf("XsBatch tick=%llu deferred=%llu sent=%llu flush_us=%llu checks=%llu reclaim_us=%llu pressure=%llu soft=%llu\n",
                        (unsigned long long)BbProcessMemory::TickMilliseconds(),batch.deferred,batch.sends,batch.flush_us,
                        batch.checks,batch.reclaim_us,(unsigned long long)(before_pressure>>20),(unsigned long long)(upload_submit_bytes>>20));
                batch.last_report=now;
                batch.deferred=batch.sends=batch.flush_us=batch.checks=batch.reclaim_us=0;
            }
            return;
        }
    }
    if (before_pressure<=2*upload_submit_bytes && batch.owner==this &&
        batch.tick==scheduler.CurrentTick() && before_pressure==batch.pressure &&
        now<batch.until && batch.extra<24) {
        const auto app=BbProcessMemory::Get();
        if (app.app_info_valid && app.available_commit>=512_MB) {
            ++batch.extra;
            ++batch.deferred;
            return;
        }
    }
    batch.owner=nullptr;
    // Report from the upload caller, as the frame callback may run on a
    // different thread. Keep a just-completed ring available for Reserve()
    // during a burst. TickFrame and pressure reclamation still trim it.
    XsUpload471::stats.report(BbProcessMemory::TickMilliseconds());
    if(before_pressure==48_MB && upload_submit_bytes==32_MB &&
       XsUpload471::enabled() && XsPressure473::enabled()) {
        const auto app=BbProcessMemory::Get();
        if(XsPressure473::paceFirst(upload_submit_bytes,before_pressure,
                                    app.available_commit,app.app_info_valid) &&
           staging_pool.PaceUpload471(upload_submit_bytes,app.available_commit,app.app_info_valid)) {
            ++XsUpload471::stats.burst;
            return;
        }
    }
    staging_pool.ReclaimCompletedUploads();
    const u64 pressure=staging_pool.UploadPressureBytes();
    const auto reclaimed=Clock::now();
    ++batch.checks;
    batch.reclaim_us+=std::chrono::duration_cast<std::chrono::microseconds>(reclaimed-start).count();
    if (now>batch.last_report+1000000) {
        if (batch.last_report)
            std::printf("XsBatch tick=%llu deferred=%llu sent=%llu flush_us=%llu checks=%llu reclaim_us=%llu pressure=%llu soft=%llu\n",
                (unsigned long long)BbProcessMemory::TickMilliseconds(),batch.deferred,batch.sends,batch.flush_us,
                batch.checks,batch.reclaim_us,(unsigned long long)(pressure>>20),(unsigned long long)(upload_submit_bytes>>20));
        batch.last_report=now;
        batch.deferred=batch.sends=batch.flush_us=batch.checks=batch.reclaim_us=0;
    }
    if (pressure<=upload_submit_bytes) return;
    if (pressure<=2*upload_submit_bytes) {
        const auto app=BbProcessMemory::Get();
        if (app.app_info_valid && app.available_commit>=512_MB) {
            const auto begin=Clock::now();
            scheduler.Flush();
            const auto end=Clock::now();
            batch.flush_us+=std::chrono::duration_cast<std::chrono::microseconds>(end-begin).count();
            ++batch.sends;
            XsUpload402::soft.fetch_add(1,std::memory_order_relaxed);
            batch.owner=this;
            batch.tick=scheduler.CurrentTick();
            batch.pressure=pressure;
            batch.until=u64(std::chrono::duration_cast<std::chrono::microseconds>(end.time_since_epoch()).count())+2000;
            batch.extra=0;
            return;
        }
    }
    if (pressure==48_MB && upload_submit_bytes==32_MB && XsUpload471::enabled()) {
        const auto app=BbProcessMemory::Get();
        if(staging_pool.PaceUpload471(upload_submit_bytes,app.available_commit,app.app_info_valid))return;
    }
    ++XsUpload471::stats.fallback;
    // Finish only at an image boundary: the detile/upload commands and their
    // host copies must complete before their staging buffers can be destroyed.
    // Use the scheduler's normal submission/completion path before trimming;
    // CPU readbacks retain their separate cache lifetime.
    scheduler.Finish();
    const u64 before = staging_pool.UploadAllocatedBytes();
    staging_pool.ReclaimCompletedUploads();
    const u64 after = staging_pool.UploadAllocatedBytes();
    if (upload_submit_reports++ < 16) {
        std::printf("Upload batch: completed %llu MiB, retained %llu MiB of upload storage\n",
                    (unsigned long long)(before >> 20), (unsigned long long)(after >> 20));
    }
}

void Runtime::DownloadImage(VideoCore::Image* src, const VideoCore::Buffer* dst,
                            std::span<const vk::BufferImageCopy> download_copies) {
    SetBackingSamples(src, src->info.num_samples);
    scheduler.EndRendering();
    const TransferMark mark{*this, "image download", *src};

    bool needs_flush =
        Transit(src, vk::ImageLayout::eTransferSrcOptimal, vk::PipelineStageFlagBits2::eCopy,
                vk::AccessFlagBits2::eTransferRead);
    for (const auto& copy : download_copies) {
        const auto copy_size = BufferImageCopySize(copy, src->info.pixel_format);
        needs_flush |= IsBufferAccessed(dst, copy.bufferOffset, copy_size, true);
    }
    if (needs_flush) {
        FlushBarriers();
    }

    scheduler.Record([image = src->GetImage(), buffer = dst->Handle(),
                      regions = scheduler.RecordData(download_copies)](vk::CommandBuffer cmdbuf) {
        cmdbuf.copyImageToBuffer(image, vk::ImageLayout::eTransferSrcOptimal, buffer,
                                 regions.size(), regions.data());
    });

    for (const auto& copy : download_copies) {
        const auto copy_size = BufferImageCopySize(copy, src->info.pixel_format);
        AccessBuffer(dst, copy.bufferOffset, copy_size, vk::PipelineStageFlagBits2::eCopy,
                     vk::AccessFlagBits2::eTransferWrite);
    }
}

void Runtime::CaptureSampledImage(VideoCore::Image* image, u64 shader_hash, u32 slot) {
    static const char* directory = std::getenv("BB_DIAGNOSTIC_IMAGE_DIR");
    if (!directory || !*directory) return;
    // Invoked only on the GPU thread during an explicitly requested frame trace.
    // Reflection inputs use compressed array textures with mipmaps. Read their
    // original block bytes too, keeping this opt-in diagnostic outside rendering.
    const auto format = image->info.pixel_format;
    const bool bc6 = format == vk::Format::eBc6HUfloatBlock || format == vk::Format::eBc6HSfloatBlock;
    // XStation 2026-11-21 (capture_bc.py): every BC format is dumped like BC6H.
    const bool bc = static_cast<int>(format) >= static_cast<int>(vk::Format::eBc1RgbUnormBlock) &&
                    static_cast<int>(format) <= static_cast<int>(vk::Format::eBc7SrgbBlock);
    if ((!bc && (image->info.resources.levels != 1 || image->info.resources.layers != 1)) ||
        image->info.size.depth != 1 || image->info.num_samples != 1 || image->info.props.is_depth ||
        !(image->usage_flags & vk::ImageUsageFlagBits::eTransferSrc)) return;
    if (!bc && format != vk::Format::eB10G11R11UfloatPack32 &&
        format != vk::Format::eR16G16B16A16Sfloat &&
        format != vk::Format::eR8G8B8A8Unorm && format != vk::Format::eR8G8B8A8Srgb &&
        format != vk::Format::eR32G32B32A32Sfloat) return;
    static std::unordered_set<u64> captured;
    static u64 captured_bytes = 0;
    std::vector<vk::BufferImageCopy> copies;
    u64 bytes = 0;
    for (u32 mip = 0; mip < image->info.resources.levels; ++mip) {
        const u32 width = std::max(1u, image->info.size.width >> mip);
        const u32 height = std::max(1u, image->info.size.height >> mip);
        const u32 row = bc ? ((width + 3) / 4) * 4 : width;
        const u32 rows = bc ? ((height + 3) / 4) * 4 : height;
        copies.push_back(vk::BufferImageCopy{
            .bufferOffset = bytes, .bufferRowLength = row, .bufferImageHeight = rows,
            .imageSubresource = {vk::ImageAspectFlagBits::eColor, mip, 0, image->info.resources.layers},
            .imageExtent = {width, height, 1}});
        bytes += u64(row) * rows * vk::blockSize(format) * image->info.resources.layers / (bc ? 16 : 1);
    }
    if (!bytes || captured.contains(image->image_uid) ||
        captured_bytes + bytes + image->info.guest_size > 768_MB) return;
    // Vulkan cannot transition back to Undefined. Skip partially initialized
    // resources instead of changing their contents or inventing a prior layout.
    if (image->backing->subresource_states.empty()) {
        if (image->backing->state.layout == vk::ImageLayout::eUndefined) return;
    } else {
        for (const auto& state : image->backing->subresource_states)
            if (state.layout == vk::ImageLayout::eUndefined) return;
    }
    captured.insert(image->image_uid); captured_bytes += bytes + image->info.guest_size;
    // The guest bytes now (texture data as the game left it), for comparing with the GPU copy.
    auto guest = std::make_shared<std::vector<u8>>(image->info.guest_size);
    std::memcpy(guest->data(), reinterpret_cast<const void*>(image->info.guest_address), guest->size());
    // Texture binding may have queued the attachment->shader-read transition.
    // Flush it separately: two transitions of one image in a single dependency
    // command do not establish ordering between those transitions.
    FlushBarriers();
    const auto saved = image->backing->state;
    const auto saved_subresources = image->backing->subresource_states;
    auto readback = std::make_shared<VideoCore::Buffer>(instance, 0, bytes, VideoCore::MemoryType::HostCached);
    DownloadImage(image, readback.get(), copies);
    if (saved_subresources.empty()) {
        Transit(image, saved.layout, saved.pl_stage, saved.access_mask);
    } else {
        for (u32 mip = 0; mip < image->info.resources.levels; ++mip) {
            for (u32 layer = 0; layer < image->info.resources.layers; ++layer) {
                const auto& state = saved_subresources[mip * image->info.resources.layers + layer];
                Transit(image, state.layout, state.pl_stage, state.access_mask,
                        VideoCore::SubresourceRange{.base = {mip, layer}, .extent = {1, 1}});
            }
        }
        image->backing->state = saved;
    }
    FlushBarriers();
    const auto path = fmt::format("{}/{:03}_{:016x}_{:016x}_{}_{}x{}_{}{}", directory,
        captured.size(), image->info.guest_address, shader_hash, slot,
        image->info.size.width, image->info.size.height, vk::to_string(format),
        bc ? fmt::format("_m{}_a{}.{}", image->info.resources.levels, image->info.resources.layers,
                         bc6 ? "bc6" : "bc") : ".raw");
    scheduler.DeferPriorityOperation([readback = std::move(readback), bytes, path, guest] {
        readback->Invalidate(0, bytes);
        if (FILE* file = std::fopen((path + ".guest").c_str(), "wb")) {
            std::fwrite(guest->data(), 1, guest->size(), file); std::fclose(file);
        }
        if (FILE* file = std::fopen(path.c_str(), "wb")) {
            std::fwrite(readback->mapped_data.data(), 1, bytes, file); std::fclose(file);
            std::printf("Lighting image capture: %s (%llu bytes)\n", path.c_str(), (unsigned long long)bytes);
        }
    });
}

void Runtime::CopyImage(VideoCore::Image* src, VideoCore::Image* dst) {
    const u32 num_mips = std::min(src->info.resources.levels, dst->info.resources.levels);

    // Format mismatch warning (safe but useful)
    if (src->info.pixel_format != dst->info.pixel_format) {
        LOG_DEBUG(Render_Vulkan,
                  "Copy between different formats: src={}, dst={}. "
                  "Result may be undefined.",
                  vk::to_string(src->info.pixel_format), vk::to_string(dst->info.pixel_format));
    }

    const u32 base_width = src->info.size.width;
    const u32 base_height = src->info.size.height;
    const u32 base_depth =
        dst->info.type == AmdGpu::ImageType::Color3D ? dst->info.size.depth : src->info.size.depth;

    // Match sample count before copying
    SetBackingSamples(dst, dst->info.num_samples, false);
    SetBackingSamples(src, src->info.num_samples);

    boost::container::small_vector<vk::ImageCopy, 8> regions;

    const vk::ImageAspectFlags src_aspect = src->aspect_mask & ~vk::ImageAspectFlagBits::eStencil;
    const vk::ImageAspectFlags dst_aspect = dst->aspect_mask & ~vk::ImageAspectFlagBits::eStencil;

    const bool src_is_2d = ConvertImageType(src->info.type) == vk::ImageType::e2D;
    const bool src_is_3d = ConvertImageType(src->info.type) == vk::ImageType::e3D;

    const bool dst_is_2d = ConvertImageType(dst->info.type) == vk::ImageType::e2D;
    const bool dst_is_3d = ConvertImageType(dst->info.type) == vk::ImageType::e3D;

    const bool is_2d_to_3d = src_is_2d && dst_is_3d;
    const bool is_3d_to_2d = src_is_3d && dst_is_2d;
    const bool is_same_type = !is_2d_to_3d && !is_3d_to_2d;

    for (u32 mip = 0; mip < num_mips; ++mip) {
        const u32 mip_w = std::max(base_width >> mip, 1u);
        const u32 mip_h = std::max(base_height >> mip, 1u);
        const u32 mip_d = std::max(base_depth >> mip, 1u);

        const auto [src_layers, dst_layers] = SanitizeCopyLayers(src->info, dst->info, mip_d);

        vk::ImageCopy region{};
        region.srcSubresource.aspectMask = src_aspect;
        region.srcSubresource.mipLevel = mip;
        region.srcSubresource.baseArrayLayer = 0;
        region.dstSubresource.aspectMask = dst_aspect;
        region.dstSubresource.mipLevel = mip;
        region.dstSubresource.baseArrayLayer = 0;

        if (is_same_type) {
            // 2D->2D OR 3D->3D
            if (src_is_3d) {
                // 3D images must use layerCount=1
                region.srcSubresource.layerCount = 1;
                region.dstSubresource.layerCount = 1;
                region.extent = vk::Extent3D(mip_w, mip_h, mip_d);
            } else {
                // Array images
                const u32 copy_layers = std::min(src_layers, dst_layers);
                region.srcSubresource.layerCount = copy_layers;
                region.dstSubresource.layerCount = copy_layers;
                region.extent = vk::Extent3D(mip_w, mip_h, 1);
            }
        } else if (is_2d_to_3d) {
            // 2D array -> 3D volume
            region.srcSubresource.layerCount = src_layers;
            region.dstSubresource.layerCount = 1;
            region.extent = vk::Extent3D(mip_w, mip_h, src_layers);
        } else if (is_3d_to_2d) {
            // 3D volume -> 2D array
            region.srcSubresource.layerCount = 1;
            region.dstSubresource.layerCount = dst_layers;
            region.extent = vk::Extent3D(mip_w, mip_h, dst_layers);
        }

        regions.push_back(region);
    }

    scheduler.EndRendering();

    bool needs_flush =
        Transit(src, vk::ImageLayout::eTransferSrcOptimal, vk::PipelineStageFlagBits2::eCopy,
                vk::AccessFlagBits2::eTransferRead);
    needs_flush |= Transit(dst, vk::ImageLayout::eTransferDstOptimal,
                           vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferWrite);
    if (needs_flush) {
        FlushBarriers();
    }

    scheduler.Record([src_image = src->GetImage(), dst_image = dst->GetImage(),
                      regions](vk::CommandBuffer cmdbuf) {
        cmdbuf.copyImage(src_image, vk::ImageLayout::eTransferSrcOptimal, dst_image,
                         vk::ImageLayout::eTransferDstOptimal, regions);
    });

    dst->flags |= (src->flags & VideoCore::ImageFlagBits::GpuModified);
    dst->flags &= ~VideoCore::ImageFlagBits::Dirty;
}

void Runtime::CopyImageWithBuffer(VideoCore::Image* src, VideoCore::Image* dst,
                                  const VideoCore::Buffer* buffer, u64 offset) {
    const u32 num_mips = std::min(src->info.resources.levels, dst->info.resources.levels);
    const u32 num_layers = std::min(src->info.resources.layers, dst->info.resources.layers);
    ASSERT(src->info.resources.layers == dst->info.resources.layers && num_mips == 1);

    SetBackingSamples(dst, dst->info.num_samples, false);
    SetBackingSamples(src, src->info.num_samples);

    vk::BufferImageCopy buffer_copy = {
        .bufferOffset = offset,
        .bufferRowLength = 0,
        .bufferImageHeight = 0,
        .imageSubresource{
            .aspectMask = src->aspect_mask & ~vk::ImageAspectFlagBits::eStencil,
            .mipLevel = 0u,
            .baseArrayLayer = 0,
            .layerCount = num_layers,
        },
        .imageOffset = {0, 0, 0},
        .imageExtent = {src->info.size.width, src->info.size.height, src->info.size.depth},
    };
    const auto copy_size = BufferImageCopySize(buffer_copy, src->info.pixel_format);

    scheduler.EndRendering();

    bool needs_flush =
        Transit(src, vk::ImageLayout::eTransferSrcOptimal, vk::PipelineStageFlagBits2::eCopy,
                vk::AccessFlagBits2::eTransferRead);
    needs_flush |= Transit(dst, vk::ImageLayout::eTransferDstOptimal,
                           vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferWrite);
    needs_flush |= IsBufferAccessed(buffer, offset, copy_size);
    if (needs_flush) {
        FlushBarriers();
    }

    const auto download_copy = buffer_copy;
    buffer_copy.imageSubresource.aspectMask = dst->aspect_mask & ~vk::ImageAspectFlagBits::eStencil;
    scheduler.Record([src_image = src->GetImage(), dst_image = dst->GetImage(),
                      handle = buffer->Handle(), download_copy,
                      upload_copy = buffer_copy](vk::CommandBuffer cmdbuf) {
        cmdbuf.copyImageToBuffer(src_image, vk::ImageLayout::eTransferSrcOptimal, handle,
                                 download_copy);
        const vk::MemoryBarrier2 post_copy_barrier = {
            .srcStageMask = vk::PipelineStageFlagBits2::eCopy,
            .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eCopy,
            .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
        };
        cmdbuf.pipelineBarrier2(vk::DependencyInfo{
            .dependencyFlags = vk::DependencyFlagBits::eByRegion,
            .memoryBarrierCount = 1u,
            .pMemoryBarriers = &post_copy_barrier,
        });
        cmdbuf.copyBufferToImage(handle, dst_image, vk::ImageLayout::eTransferDstOptimal,
                                 upload_copy);
    });

    dst->flags |= (src->flags & VideoCore::ImageFlagBits::GpuModified);
    dst->flags &= ~VideoCore::ImageFlagBits::Dirty;
}

void Runtime::CopyMip(VideoCore::Image* src, VideoCore::Image* dst, u32 mip, u32 slice) {
    const auto dst_dim = dst->info.props.is_block ? 2 : 0;
    const auto mip_block_w = std::max(dst->info.size.width >> (mip + dst_dim), 1u);
    const auto mip_block_h = std::max(dst->info.size.height >> (mip + dst_dim), 1u);
    const auto mip_block_p = std::max(dst->info.mips_layout[mip].pitch >> dst_dim, 1u);

    const auto src_dim = src->info.props.is_block ? 2 : 0;
    ASSERT(mip_block_w == (src->info.size.width >> src_dim));
    ASSERT(mip_block_h == (src->info.size.height >> src_dim));
    ASSERT(mip_block_p == (src->info.pitch >> src_dim));

    const auto [src_layers, dst_layers] =
        SanitizeCopyLayers(src->info, dst->info, src->info.size.depth);

    const vk::ImageCopy image_copy{
        .srcSubresource{
            .aspectMask = src->aspect_mask,
            .mipLevel = 0,
            .baseArrayLayer = 0,
            .layerCount = src_layers,
        },
        .dstSubresource{
            .aspectMask = src->aspect_mask,
            .mipLevel = mip,
            .baseArrayLayer = slice,
            .layerCount = dst_layers,
        },
        .extent = {src->info.size.width, src->info.size.height, src->info.size.depth},
    };

    SetBackingSamples(dst, dst->info.num_samples);
    SetBackingSamples(src, src->info.num_samples);

    scheduler.EndRendering();

    bool needs_flush =
        Transit(src, vk::ImageLayout::eTransferSrcOptimal, vk::PipelineStageFlagBits2::eCopy,
                vk::AccessFlagBits2::eTransferRead);
    needs_flush |= Transit(dst, vk::ImageLayout::eTransferDstOptimal,
                           vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferWrite);
    if (needs_flush) {
        FlushBarriers();
    }

    scheduler.Record([src_image = src->GetImage(), dst_image = dst->GetImage(),
                      image_copy](vk::CommandBuffer cmdbuf) {
        cmdbuf.copyImage(src_image, vk::ImageLayout::eTransferSrcOptimal, dst_image,
                         vk::ImageLayout::eTransferDstOptimal, image_copy);
    });

    dst->flags |= (src->flags & VideoCore::ImageFlagBits::GpuModified);
    dst->flags &= ~VideoCore::ImageFlagBits::Dirty;
}

void Runtime::CopyColorAndDepth(VideoCore::Image* src, VideoCore::Image* dst) {
    if (src->info.num_samples == 1 && dst->info.num_samples == 1) {
        if (instance.IsMaintenance8Supported() ||
            src->info.props.is_depth == dst->info.props.is_depth) {
            CopyImage(src, dst);
        } else {
            // Perform depth from/to color copy using the intermediate copy buffer.
            const vk::BufferImageCopy footprint{
                .imageSubresource = {src->aspect_mask & ~vk::ImageAspectFlagBits::eStencil, 0, 0,
                    std::min(src->info.resources.layers, dst->info.resources.layers)},
                .imageExtent = {src->info.size.width, src->info.size.height, src->info.size.depth},
            };
            const u64 copy_bytes = std::max(BufferImageCopySize(footprint, src->info.pixel_format),
                                            BufferImageCopySize(footprint, dst->info.pixel_format));
            const auto copy_ref =
                staging_pool.Request(copy_bytes, VideoCore::MemoryType::DeviceLocal);
            CopyImageWithBuffer(src, dst, copy_ref.buffer, copy_ref.offset);
        }
    } else if (src->info.num_samples == 1 && dst->info.num_samples > 1 &&
               dst->info.props.is_depth) {
        // Perform a rendering pass to transfer the channels of source as samples in dest.
        bool needs_flush =
            Transit(src, vk::ImageLayout::eShaderReadOnlyOptimal,
                    vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderRead);
        needs_flush |= Transit(dst, vk::ImageLayout::eDepthStencilAttachmentOptimal,
                               vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                   vk::PipelineStageFlagBits2::eLateFragmentTests,
                               vk::AccessFlagBits2::eDepthStencilAttachmentWrite);
        if (needs_flush) {
            FlushBarriers();
        }

        blit_helper->ReinterpretColorAsMsDepth(
            dst->info.size.width, dst->info.size.height, dst->info.num_samples,
            src->info.pixel_format, dst->info.pixel_format, src->GetImage(), dst->GetImage());
    } else {
        LOG_WARNING(Render_Vulkan, "Unimplemented depth overlap copy");
    }
}

void Runtime::CopyDepthStencil(VideoCore::Image* src, VideoCore::Image* dst,
                               const VideoCore::SubresourceRange& sub_range) {
    scheduler.EndRendering();

    bool needs_flush =
        Transit(src, vk::ImageLayout::eTransferSrcOptimal, vk::PipelineStageFlagBits2::eCopy,
                vk::AccessFlagBits2::eTransferRead);
    needs_flush |= Transit(dst, vk::ImageLayout::eTransferDstOptimal,
                           vk::PipelineStageFlagBits2::eCopy, vk::AccessFlagBits2::eTransferWrite);
    if (needs_flush) {
        FlushBarriers();
    }

    const auto aspect_mask = src->aspect_mask & dst->aspect_mask;

    const vk::ImageCopy region = {
        .srcSubresource{
            .aspectMask = aspect_mask,
            .mipLevel = 0,
            .baseArrayLayer = sub_range.base.layer,
            .layerCount = sub_range.extent.layers,
        },
        .srcOffset = {0, 0, 0},
        .dstSubresource{
            .aspectMask = aspect_mask,
            .mipLevel = 0,
            .baseArrayLayer = sub_range.base.layer,
            .layerCount = sub_range.extent.layers,
        },
        .dstOffset = {0, 0, 0},
        .extent = {dst->info.size.width, dst->info.size.height, 1},
    };

    scheduler.Record([src_image = src->GetImage(), dst_image = dst->GetImage(),
                      region](vk::CommandBuffer cmdbuf) {
        cmdbuf.copyImage(src_image, vk::ImageLayout::eTransferSrcOptimal, dst_image,
                         vk::ImageLayout::eTransferDstOptimal, region);
    });

    dst->flags |= VideoCore::ImageFlagBits::GpuModified;
    dst->flags &= ~VideoCore::ImageFlagBits::Dirty;
}

void Runtime::ResolveImage(VideoCore::Image* src, VideoCore::Image* dst,
                           const VideoCore::SubresourceRange& src_range,
                           const VideoCore::SubresourceRange& dst_range) {
    SetBackingSamples(dst, 1, false);
    scheduler.EndRendering();

    const bool needs_resolve = src->backing->num_samples != 1;
    const auto dst_stage =
        needs_resolve ? vk::PipelineStageFlagBits2::eResolve : vk::PipelineStageFlagBits2::eCopy;

    bool needs_flush = Transit(src, vk::ImageLayout::eTransferSrcOptimal, dst_stage,
                               vk::AccessFlagBits2::eTransferRead);
    needs_flush |= Transit(dst, vk::ImageLayout::eTransferDstOptimal, dst_stage,
                           vk::AccessFlagBits2::eTransferWrite);
    if (needs_flush) {
        FlushBarriers();
    }

    const auto [src_layers, dst_layers] = SanitizeCopyLayers(src->info, dst->info, 1);
    if (!needs_resolve) {
        const vk::ImageCopy region = {
            .srcSubresource{
                .aspectMask = vk::ImageAspectFlagBits::eColor,
                .mipLevel = 0,
                .baseArrayLayer = src_range.base.layer,
                .layerCount = src_layers,
            },
            .srcOffset = {0, 0, 0},
            .dstSubresource{
                .aspectMask = vk::ImageAspectFlagBits::eColor,
                .mipLevel = 0,
                .baseArrayLayer = dst_range.base.layer,
                .layerCount = dst_layers,
            },
            .dstOffset = {0, 0, 0},
            .extent = {src->info.size.width, src->info.size.height, 1},
        };
        scheduler.Record([src_image = src->GetImage(), dst_image = dst->GetImage(),
                          region](vk::CommandBuffer cmdbuf) {
            cmdbuf.copyImage(src_image, vk::ImageLayout::eTransferSrcOptimal, dst_image,
                             vk::ImageLayout::eTransferDstOptimal, region);
        });
    } else {
        const vk::ImageResolve region = {
            .srcSubresource{
                .aspectMask = vk::ImageAspectFlagBits::eColor,
                .mipLevel = 0,
                .baseArrayLayer = src_range.base.layer,
                .layerCount = src_layers,
            },
            .srcOffset = {0, 0, 0},
            .dstSubresource{
                .aspectMask = vk::ImageAspectFlagBits::eColor,
                .mipLevel = 0,
                .baseArrayLayer = dst_range.base.layer,
                .layerCount = dst_layers,
            },
            .dstOffset = {0, 0, 0},
            .extent = {src->info.size.width, src->info.size.height, 1},
        };
        scheduler.Record([src_image = src->GetImage(), dst_image = dst->GetImage(),
                          region](vk::CommandBuffer cmdbuf) {
            cmdbuf.resolveImage(src_image, vk::ImageLayout::eTransferSrcOptimal, dst_image,
                                vk::ImageLayout::eTransferDstOptimal, region);
        });
    }

    dst->flags |= VideoCore::ImageFlagBits::GpuModified;
    dst->flags &= ~VideoCore::ImageFlagBits::Dirty;
}

void Runtime::ClearImage(VideoCore::Image* dst, const VideoCore::SubresourceRange& range,
                         const vk::ClearValue& clear_value) {
    scheduler.EndRendering();

    const bool needs_flush =
        Transit(dst, vk::ImageLayout::eTransferDstOptimal, vk::PipelineStageFlagBits2::eClear,
                vk::AccessFlagBits2::eTransferWrite, range);
    if (needs_flush) {
        FlushBarriers();
    }

    const vk::ImageSubresourceRange vk_range = {
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .baseMipLevel = range.base.level,
        .levelCount = range.extent.levels,
        .baseArrayLayer = range.base.layer,
        .layerCount = range.extent.layers,
    };
    scheduler.Record([image = dst->GetImage(), color = clear_value.color,
                      vk_range](vk::CommandBuffer cmdbuf) {
        cmdbuf.clearColorImage(image, vk::ImageLayout::eTransferDstOptimal, color, vk_range);
    });

    dst->flags |= VideoCore::ImageFlagBits::GpuModified;
    dst->flags &= ~VideoCore::ImageFlagBits::Dirty;
}

void Runtime::SetBackingSamples(VideoCore::Image* image, u32 num_samples, bool copy_backing) {
    BeforeImageAccess();
    auto& backing = image->backing;
    auto& backing_images = image->backing_images;
    const auto& info = image->info;
    if (!backing || backing->num_samples == num_samples) {
        return;
    }
    ASSERT_MSG(!image->info.props.is_depth, "Swapping samples is only valid for color images");
    VideoCore::Image::BackingImage* new_backing;
    auto it = std::ranges::find(backing_images, num_samples,
                                &VideoCore::Image::BackingImage::num_samples);
    if (it == backing_images.end()) {
        auto new_image_ci = backing->image.image_ci;
        new_image_ci.samples = LiverpoolToVK::NumSamples(num_samples, image->supported_samples);

        new_backing = &backing_images.emplace_back();
        new_backing->num_samples = num_samples;
        new_backing->image = VideoCore::UniqueImage{instance.GetDevice(), instance.GetAllocator()};
        new_backing->image.Create(new_image_ci);

        Vulkan::SetObjectName(instance.GetDevice(), new_backing->image.image,
                              "Image {}x{}x{} {} {} {:#x}:{:#x} L:{} M:{} S:{} (backing)",
                              info.size.width, info.size.height, info.size.depth,
                              AmdGpu::NameOf(info.tile_mode), vk::to_string(info.pixel_format),
                              info.guest_address, info.guest_size, info.resources.layers,
                              info.resources.levels, num_samples);
    } else {
        new_backing = std::addressof(*it);
    }

    if (copy_backing) {
        scheduler.EndRendering();
        ASSERT(image->info.resources.levels == 1 && image->info.resources.layers == 1);

        // Transition current backing to shader read layout
        Transit(image, vk::ImageLayout::eShaderReadOnlyOptimal,
                vk::PipelineStageFlagBits2::eFragmentShader, vk::AccessFlagBits2::eShaderRead);

        // Transition dest backing to color attachment layout, not caring of previous contents
        constexpr auto dst_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
        constexpr auto dst_access =
            vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite;
        constexpr auto dst_layout = vk::ImageLayout::eColorAttachmentOptimal;
        image_barriers.push_back(vk::ImageMemoryBarrier2{
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask = dst_stage,
            .dstAccessMask = dst_access,
            .oldLayout = vk::ImageLayout::eUndefined,
            .newLayout = dst_layout,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = new_backing->image,
            .subresourceRange{
                .aspectMask = image->aspect_mask,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = image->info.resources.layers,
            },
        });
        FlushBarriers();

        // Copy between ms and non ms backing images
        blit_helper->CopyBetweenMsImages(
            info.size.width, info.size.height, new_backing->num_samples, info.pixel_format,
            backing->num_samples > 1, backing->image, new_backing->image);

        // Update current layout in tracker to new backings layout
        new_backing->state.layout = dst_layout;
        new_backing->state.access_mask = dst_access;
        new_backing->state.pl_stage = dst_stage;
    }

    backing = new_backing;
}

bool Runtime::IsBufferAccessed(const VideoCore::Buffer* handle, u64 offset, u64 size,
                               bool check_read_access) {
    const AddressRange range = {
        .resource = reinterpret_cast<u64>(handle),
        .range_start = offset,
        .range_end = offset + size - 1,
    };
    bool has_access = barrier_tracker.FindRange(range, Access::Write);
    if (check_read_access && !has_access) {
        has_access |= barrier_tracker.FindRange(range, Access::Read);
    }
    return has_access;
}

void Runtime::AccessBuffer(const VideoCore::Buffer* handle, u64 offset, u64 size,
                           vk::PipelineStageFlags2 src_stage, vk::AccessFlags2 src_access) {
    AddressRange range = {
        .resource = reinterpret_cast<u64>(handle),
        .range_start = offset,
        .range_end = offset + size - 1,
    };

    constexpr static vk::AccessFlags2 READ_MASK =
        vk::AccessFlagBits2::eIndirectCommandRead |
        vk::AccessFlagBits2::eIndexRead | vk::AccessFlagBits2::eVertexAttributeRead |
        vk::AccessFlagBits2::eUniformRead | vk::AccessFlagBits2::eShaderRead |
        vk::AccessFlagBits2::eColorAttachmentRead |
        vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eTransferRead |
        vk::AccessFlagBits2::eMemoryRead;

    constexpr static vk::AccessFlags2 WRITE_MASK =
        vk::AccessFlagBits2::eShaderWrite | vk::AccessFlagBits2::eColorAttachmentWrite |
        vk::AccessFlagBits2::eDepthStencilAttachmentWrite | vk::AccessFlagBits2::eTransferWrite |
        vk::AccessFlagBits2::eMemoryWrite | vk::AccessFlagBits2::eTransformFeedbackWriteEXT;

    if (src_access & WRITE_MASK) VideoCore::NoteMappedWrite(&scheduler,handle,offset,size);
    // bbport: reads are tracked at 4 KiB granularity. Constant data comes from ring allocations
    // at a new offset every draw; rounded, they land in ranges already present and the
    // insert returns early instead of growing the tree until the next barrier flush.
    // Wider read ranges only add barriers, never drop one.
    if (!(src_access & WRITE_MASK) && !BbToggle::Disabled(BbToggle::CoarseReadTracking)) {
        range.range_start &= ~u64{0xFFF};
        range.range_end |= 0xFFF;
    }
    const auto insert = [&](Access access) {
        if (BbToggle::Disabled(BbToggle::AccessMemo)) {
            barrier_tracker.InsertRange(range, access);
            return;
        }
        u64 hash = range.resource ^ range.range_start * 0x9E3779B97F4A7C15ull ^
                   range.range_end << 13 ^ u64(access) << 61;
        hash = (hash ^ hash >> 31) * 0xFF51AFD7ED558CCDull;
        auto& memo = access_memo[(hash ^ hash >> 29) % access_memo.size()];
        if (memo.epoch == access_epoch && memo.resource == range.resource &&
            memo.start == range.range_start && memo.end == range.range_end &&
            memo.access == u32(access)) {
            return;
        }
        barrier_tracker.InsertRange(range, access);
        memo = {range.resource, range.range_start, range.range_end, access_epoch, u32(access)};
    };
    if (src_access & WRITE_MASK) {
        insert(Access::Write);
    }
    if (src_access & READ_MASK) {
        insert(Access::Read);
    }

    memory_barrier.srcStageMask |= src_stage;
    memory_barrier.srcAccessMask |= src_access & WRITE_MASK;
}

void Runtime::FlushBarriers() {
    BeforeImageAccess();
    vk::DependencyInfo dep_info{};

    if (memory_barrier.srcStageMask) {
        dep_info.pMemoryBarriers = &memory_barrier;
        dep_info.memoryBarrierCount = 1U;
    }
    if (!image_barriers.empty()) {
        dep_info.pImageMemoryBarriers = image_barriers.data();
        dep_info.imageMemoryBarrierCount = static_cast<u32>(image_barriers.size());
    }

    if (!dep_info.memoryBarrierCount && !dep_info.imageMemoryBarrierCount) {
        return;
    }

    scheduler.EndRendering();
    scheduler.Record([memory = memory_barrier, has_memory = dep_info.memoryBarrierCount != 0,
                      images = scheduler.RecordData(std::span<const vk::ImageMemoryBarrier2>(
                          image_barriers.data(), image_barriers.size()))](vk::CommandBuffer cmdbuf) {
        const vk::DependencyInfo info = {
            .memoryBarrierCount = has_memory ? 1U : 0U,
            .pMemoryBarriers = has_memory ? &memory : nullptr,
            .imageMemoryBarrierCount = static_cast<u32>(images.size()),
            .pImageMemoryBarriers = images.data(),
        };
        cmdbuf.pipelineBarrier2(info);
    });

    memory_barrier.srcStageMask = vk::PipelineStageFlagBits2::eNone;
    memory_barrier.srcAccessMask = vk::AccessFlagBits2::eNone;

    image_barriers.clear();
    barrier_tracker.Clear();
    ++access_epoch;
}

} // namespace Vulkan
