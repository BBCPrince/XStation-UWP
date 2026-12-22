// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/debug.h"
#include "common/elf_info.h"
#include "common/io_file.h"
#include "common/path_util.h"
#include "common/singleton.h"
#include "core/debug_state.h"
#include "core/emulator_settings.h"
#include "sdl_window.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/renderdoc.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "bbport_overlay.h"
#include "video_core/renderer_vulkan/vk_temporal_upscaler.h"
#include "video_core/renderer_vulkan/vk_presenter.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/texture_cache/image.h"
#include "bbport_toggles.h"
#include "xs_flip219.h"
#include "pace430.h"
#include "flow443.h"
#include "adaptive463.h"
#include "bbport_process_memory.h"
#include "bb_flicker_detector.h"
extern "C" void bb_mark_mesh(u64 tick) {
    Vulkan::BbFlicker::MarkMesh(tick);
}
extern "C" void bb_drain_hitch_captures() {
    Vulkan::BbFlicker::DrainCaptures();
}
#include "video_core/renderer_vulkan/vk_frame_generation.h"
#include <thread>
#include <vk_mem_alloc.h>

extern "C" void bb_stall_present(void); // bbport: stall sampler heartbeat (probe.c)

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <csetjmp>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <memory>
#include <span>
#include <sstream>
#include <system_error>
#include <vector>
#include <vk_mem_alloc.h>
#ifdef MemoryBarrier
#undef MemoryBarrier // bbport: winnt.h macro (through fmt), clashes with vk::MemoryBarrier
#endif

namespace Vulkan {
// Keep the shorter native 60 queue even after a stall. Clamp here so a
// saved four-extra-slot configuration cannot restore the spare frame.
// Never remove a swapchain image or increase an already shorter queue.
static constexpr unsigned PresentationSlots468(unsigned images, unsigned extra,
                                               bool native60, bool generated) {
    if (generated) return images + 2;
    if (!native60) return images + extra;
    const unsigned room = images < 5 ? 5 - images : 0;
    return images + (extra < room ? extra : room);
}
static_assert(PresentationSlots468(2,4,true,false)==5);
static_assert(PresentationSlots468(2,3,true,false)==5);
static_assert(PresentationSlots468(2,1,true,false)==3);
static_assert(PresentationSlots468(2,4,false,true)==4);
static_assert(PresentationSlots468(2,0,false,false)==2);
static int AdaptiveOption() {
    static const int option = Queue429::Read("xs-adapt463.txt",Queue429::Native60() ? '1' : 0);
    return option;
}

namespace {
// No change to queue order. Each slot carries the timeline of its last GPU use,
// including an unpresented draw when the swapchain was minimized or skipped.
bool UsePresentTimeline() {
    static const bool enabled = [] {
        const auto* setting = std::getenv("BB_PRESENT_TIMELINE");
        return !setting || *setting != '0';
    }();
    return enabled;
}

void WaitForSlot(vk::Device device, Scheduler& scheduler, Frame& frame) {
    const bool timeline = UsePresentTimeline();
    auto* sem = scheduler.GetWorkSemaphore();
    if (timeline && (!frame.ready_semaphore ||
        (frame.ready_semaphore == sem->Handle() && sem->IsFree(frame.ready_tick)))) return;
    const auto begin = XsFlip::now();
    const auto target = frame.ready_tick;
    const auto handle = frame.ready_semaphore;
    u64 completed = 0;
    unsigned timeouts = 0;
    for (;;) {
        vk::Result result;
        if (timeline) {
            const auto current = device.getSemaphoreCounterValue(handle);
            ASSERT_MSG(current.result == vk::Result::eSuccess,
                       "Frame completion query failed: {}", vk::to_string(current.result));
            completed = current.value;
            if (completed >= target) break;
            const vk::SemaphoreWaitInfo wait{
                .semaphoreCount = 1, .pSemaphores = &handle, .pValues = &target,
            };
            // Recheck once after a long frame in case notification lagged
            // completion. A timeout never releases an outstanding slot.
            result = device.waitSemaphores(&wait, timeouts ? UINT64_MAX : 16000000ULL);
        } else {
            result = device.waitForFences(frame.present_done, false, UINT64_MAX);
        }
        if (result == vk::Result::eSuccess) break;
        ASSERT_MSG(result == vk::Result::eTimeout, "Frame wait failed: {}", vk::to_string(result));
        ++timeouts;
    }
    const auto elapsed = XsFlip::now() - begin;
    if (elapsed >= 8000) {
        std::printf("XsSlot tick=%llu slot=%u timeline=%d wait_us=%lld goal=%llu observed=%llu timeouts=%u\n",
            (unsigned long long)BbProcessMemory::TickMilliseconds(), unsigned(frame.id),
            int(timeline), elapsed, (unsigned long long)target, (unsigned long long)completed, timeouts);
    }
}
} // namespace

bool CanBlitToSwapchain(const vk::PhysicalDevice physical_device, vk::Format format) {
    const vk::FormatProperties props{physical_device.getFormatProperties(format)};
    return static_cast<bool>(props.optimalTilingFeatures & vk::FormatFeatureFlagBits::eBlitDst);
}

[[nodiscard]] vk::ImageSubresourceLayers MakeImageSubresourceLayers() {
    return vk::ImageSubresourceLayers{
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .mipLevel = 0,
        .baseArrayLayer = 0,
        .layerCount = 1,
    };
}

[[nodiscard]] vk::ImageBlit MakeImageBlit(s32 frame_width, s32 frame_height, s32 dst_width,
                                          s32 dst_height, s32 offset_x, s32 offset_y) {
    return vk::ImageBlit{
        .srcSubresource = MakeImageSubresourceLayers(),
        .srcOffsets =
            std::array{
                vk::Offset3D{
                    .x = 0,
                    .y = 0,
                    .z = 0,
                },
                vk::Offset3D{
                    .x = frame_width,
                    .y = frame_height,
                    .z = 1,
                },
            },
        .dstSubresource = MakeImageSubresourceLayers(),
        .dstOffsets =
            std::array{
                vk::Offset3D{
                    .x = offset_x,
                    .y = offset_y,
                    .z = 0,
                },
                vk::Offset3D{
                    .x = offset_x + dst_width,
                    .y = offset_y + dst_height,
                    .z = 1,
                },
            },
    };
}

[[nodiscard]] vk::ImageBlit MakeImageBlitStretch(s32 frame_width, s32 frame_height,
                                                 s32 swapchain_width, s32 swapchain_height) {
    return MakeImageBlit(frame_width, frame_height, swapchain_width, swapchain_height, 0, 0);
}

static vk::Rect2D FitImage(s32 frame_width, s32 frame_height, s32 swapchain_width,
                           s32 swapchain_height) {
    float frame_aspect = static_cast<float>(frame_width) / frame_height;
    float swapchain_aspect = static_cast<float>(swapchain_width) / swapchain_height;

    u32 dst_width = swapchain_width;
    u32 dst_height = swapchain_height;

    if (frame_aspect > swapchain_aspect) {
        dst_height = static_cast<s32>(swapchain_width / frame_aspect);
    } else {
        dst_width = static_cast<s32>(swapchain_height * frame_aspect);
    }

    const s32 offset_x = (swapchain_width - dst_width) / 2;
    const s32 offset_y = (swapchain_height - dst_height) / 2;

    return vk::Rect2D{{offset_x, offset_y}, {dst_width, dst_height}};
}


// XStation 2026-12-01: FSR 3.1 frame generation (BB_FRAME_GEN=fsr3), cut down from the TLOU engine (bbport 1.94).
namespace {
struct BbGenerated {
    VmaAllocation allocation{};
    vk::Image image{};
    vk::ImageView view{};
    u32 width = 0, height = 0;
    u32 count = 0; ///< generated frames made for the frame now in this slot (0 or 1)
};
std::unique_ptr<FrameGenerator> g_fg;
std::array<BbGenerated, 32> g_generated{};
std::chrono::steady_clock::time_point g_last_game_present{};
double g_game_frame_ms = 33.3;

void BbDestroyGenerated(const Instance& instance, u8 id) {
    auto& g = g_generated[id % g_generated.size()];
    if (g.view) instance.GetDevice().destroyImageView(g.view);
    if (g.image) vmaDestroyImage(instance.GetAllocator(), VkImage(g.image), g.allocation);
    g = {};
}

/// The frame's generated image at its size, or false without memory (then none is made).
bool BbEnsureGenerated(const Instance& instance, u8 id, u32 width, u32 height) {
    auto& g = g_generated[id % g_generated.size()];
    if (g.image && g.width == width && g.height == height) return true;
    BbDestroyGenerated(instance, id);
    const VkImageCreateInfo image_info = static_cast<VkImageCreateInfo>(vk::ImageCreateInfo{
        .imageType = vk::ImageType::e2D,
        .format = FrameGenerator::ColorFormat,
        .extent = {width, height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = vk::SampleCountFlagBits::e1,
        .usage = vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
                 vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eTransferDst,
    });
    const VmaAllocationCreateInfo alloc_info = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    VkImage image{};
    if (vmaCreateImage(instance.GetAllocator(), &image_info, &alloc_info, &image, &g.allocation,
                       nullptr) != VK_SUCCESS) {
        static bool said = false;
        if (!said) { said = true; std::printf("Frame generation: no memory for a generated frame\n"); }
        g = {};
        return false;
    }
    g.image = vk::Image{image};
    g.view = Check<"create generated frame view">(instance.GetDevice().createImageView({
        .image = g.image,
        .viewType = vk::ImageViewType::e2D,
        .format = FrameGenerator::ColorFormat,
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
    }));
    g.width = width;
    g.height = height;
    return true;
}
} // namespace

[[nodiscard]] vk::ImageBlit MakeImageBlitFit(s32 frame_width, s32 frame_height, s32 swapchain_width,
                                             s32 swapchain_height) {
    const auto& dst_rect = FitImage(frame_width, frame_height, swapchain_width, swapchain_height);

    return MakeImageBlit(frame_width, frame_height, dst_rect.extent.width, dst_rect.extent.height,
                         dst_rect.offset.x, dst_rect.offset.y);
}

// bbport: screenshot capture and ImGui overlays removed; the port presents directly.

Presenter::Presenter(Frontend::WindowSDL& window_, AmdGpu::Liverpool* liverpool_)
    : window{window_}, liverpool{liverpool_},
      instance{window, EmulatorSettings.GetGpuId(), EmulatorSettings.IsVkValidationEnabled(),
               EmulatorSettings.IsVkCrashDiagnosticEnabled()},
      draw_scheduler{instance, true}, present_scheduler{instance}, flip_scheduler{instance},
      swapchain{instance, window}, runtime{instance, draw_scheduler},
      rasterizer{std::make_unique<Rasterizer>(instance, draw_scheduler, runtime, liverpool)},
      texture_cache{rasterizer->GetTextureCache()} {
    const u32 num_images = swapchain.GetImageCount();
    const vk::Device device = instance.GetDevice();

    // Create presentation frames.
    // XStation 2026-12-01: two more presentation frames with frame generation (the game must not wait for one).
    const auto& flow=Flow443::Read();
    const bool generated = FrameGenerator::EnvWanted();
    const bool native60 = Queue429::Native60() && !generated;
    const u32 frame_count = PresentationSlots468(num_images, flow.slots, native60, generated);
    std::printf("XsSlots468 native60=%d images=%u requestedExtra=%d allocated=%u\n",
                int(native60),num_images,flow.slots,frame_count);
    std::printf("XsFlow443 active=%d extra=%d rate=%d fg=%d\n", int(flow.active),
                int(frame_count-num_images),flow.hz1000,int(generated));
    std::printf("XsAdapt463 enabled=%d slots=%u rate=%d\n",
                int(Adaptive463::Enabled(AdaptiveOption(),
                    !FrameGenerator::EnvWanted() && flow.active, Queue429::Mode(),
                    flow.hz1000, frame_count)), frame_count, flow.hz1000);
    last_submit_frame = nullptr;
    std::printf("XsSlot timeline=%d slots=%u\n", int(UsePresentTimeline()), frame_count);
    present_frames.resize(frame_count);
    for (u32 i = 0; i < frame_count; i++) {
        Frame& frame = present_frames[i];
        frame.id = i;
        frame.ready_semaphore = nullptr;
        frame.ready_tick = 0;
        auto fence = Check<"create present done fence">(
            device.createFence({.flags = vk::FenceCreateFlagBits::eSignaled}));
        frame.present_done = fence;
        free_queue.push(&frame);
    }

    fsr_settings.enable = EmulatorSettings.IsFsrEnabled();
    fsr_settings.use_rcas = EmulatorSettings.IsRcasEnabled();
    fsr_settings.rcas_attenuation =
        static_cast<float>(EmulatorSettings.GetRcasAttenuation() / 1000.f);

    fsr_pass.Create(device, instance.GetAllocator(), num_images);
    // XStation 2026-12-01: while frame generation is on, frames are composed in RGBA8 (what it reads and
    // writes) and blitted into the swapchain's format.
    pp_pass.Create(device, FrameGenerator::EnvWanted() ? FrameGenerator::ColorFormat
                                                       : swapchain.GetSurfaceFormat().format);
    // XStation 2026-12-01: the overlay may draw over two images per frame with frame generation.
    BbOverlay::Init(instance, swapchain.GetSurfaceFormat().format,
                    FrameGenerator::EnvWanted() ? (num_images + 2) * 2 : num_images);
    if (FrameGenerator::EnvWanted()) {
        g_fg = std::make_unique<FrameGenerator>(instance, draw_scheduler);
        g_bb_frame_generator = g_fg.get();
    }

}

Presenter::~Presenter() {

    draw_scheduler.Finish();
    present_scheduler.Finish();
    flip_scheduler.Finish();
    Check(draw_scheduler.CommandBuffer().reset());
    Check(present_scheduler.CommandBuffer().reset());
    Check(flip_scheduler.CommandBuffer().reset());

    const vk::Device device = instance.GetDevice();
    g_bb_frame_generator = nullptr;
    g_fg.reset();
    for (u8 i = 0; i < g_generated.size(); ++i) {
        BbDestroyGenerated(instance, i);
    }
    for (auto& frame : present_frames) {
        vmaDestroyImage(instance.GetAllocator(), frame.image, frame.allocation);
        device.destroyImageView(frame.image_view);
        device.destroyFence(frame.present_done);
    }
}

bool Presenter::IsVideoOutSurface(const AmdGpu::ColorBuffer& color_buffer) const {
    return std::ranges::find(vo_buffers_addr, color_buffer.Address()) != vo_buffers_addr.cend();
}

void Presenter::RecreateFrame(Frame* frame, u32 width, u32 height) {
    const vk::Device device = instance.GetDevice();
    if (frame->image_view) {
        device.destroyImageView(frame->image_view);
    }
    if (frame->image) {
        vmaDestroyImage(instance.GetAllocator(), frame->image, frame->allocation);
    }

    BbDestroyGenerated(instance, frame->id);
    const vk::Format format = g_fg ? FrameGenerator::ColorFormat : swapchain.GetSurfaceFormat().format;
    const vk::ImageCreateInfo image_info = {
        .flags = vk::ImageCreateFlagBits::eMutableFormat,
        .imageType = vk::ImageType::e2D,
        .format = format,
        .extent = {width, height, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = vk::SampleCountFlagBits::e1,
        .usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferDst |
                 vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eSampled,
    };

    const VmaAllocationCreateInfo alloc_info = {
        .flags = VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
        .requiredFlags = 0,
        .preferredFlags = 0,
        .pool = VK_NULL_HANDLE,
        .pUserData = nullptr,
    };

    VkImage unsafe_image{};
    VkImageCreateInfo unsafe_image_info = static_cast<VkImageCreateInfo>(image_info);

    VkResult result = vmaCreateImage(instance.GetAllocator(), &unsafe_image_info, &alloc_info,
                                     &unsafe_image, &frame->allocation, nullptr);
    if (result != VK_SUCCESS) [[unlikely]] {
        LOG_CRITICAL(Render_Vulkan, "Failed allocating texture with error {}",
                     vk::to_string(vk::Result{result}));
        UNREACHABLE();
    }
    frame->image = vk::Image{unsafe_image};
    SetObjectName(device, frame->image, "Frame image #{}", frame->id);

    const vk::ImageViewCreateInfo view_info = {
        .image = frame->image,
        .viewType = vk::ImageViewType::e2D,
        .format = format,
        .subresourceRange{
            .aspectMask = vk::ImageAspectFlagBits::eColor,
            .baseMipLevel = 0,
            .levelCount = 1,
            .baseArrayLayer = 0,
            .layerCount = 1,
        },
    };
    auto view = Check<"create frame image view">(device.createImageView(view_info));
    frame->image_view = view;
    frame->width = width;
    frame->height = height;

    frame->is_hdr = swapchain.GetHDR();
}

Frame* Presenter::PrepareLastFrame() {
    Frame* frame;
    {
        // Redraw only while the previous slot is still ours. Move the
        // borrowed slot out of the free list until Present returns it.
        std::scoped_lock lock{free_mutex};
        if (!last_submit_frame || free_queue.empty() || free_queue.back() != last_submit_frame)
            return nullptr;
        frame = last_submit_frame;
        last_submit_frame = nullptr;
        for (auto left = free_queue.size() - 1; left; --left) {
            free_queue.push(free_queue.front());
            free_queue.pop();
        }
        free_queue.pop();
    }
    WaitForSlot(instance.GetDevice(), present_scheduler, *frame);

    auto& scheduler = flip_scheduler;
    scheduler.EndRendering();
    const auto cmdbuf = scheduler.CommandBuffer();

    const auto frame_subresources = vk::ImageSubresourceRange{
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = VK_REMAINING_ARRAY_LAYERS,
    };

    const auto pre_barrier =
        vk::ImageMemoryBarrier2{.srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentRead,
                                .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
                                .oldLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
                                .newLayout = vk::ImageLayout::eGeneral,
                                .image = frame->image,
                                .subresourceRange{frame_subresources}};

    cmdbuf.pipelineBarrier2(vk::DependencyInfo{
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &pre_barrier,
    });

    // Flush frame creation commands.
    frame->ready_semaphore = scheduler.GetWorkSemaphore()->Handle();
    frame->ready_tick = scheduler.CurrentTick();
    SubmitInfo info{};
    scheduler.Flush(info);
    return frame;
}

static vk::Format GetFrameViewFormat(const Libraries::VideoOut::PixelFormat format) {
    switch (format) {
    case Libraries::VideoOut::PixelFormat::A8B8G8R8Srgb:
        return vk::Format::eR8G8B8A8Srgb;
    case Libraries::VideoOut::PixelFormat::A8R8G8B8Srgb:
        return vk::Format::eB8G8R8A8Srgb;
    case Libraries::VideoOut::PixelFormat::A2R10G10B10:
    case Libraries::VideoOut::PixelFormat::A2R10G10B10Srgb:
    case Libraries::VideoOut::PixelFormat::A2R10G10B10Bt2020Pq:
        return vk::Format::eA2R10G10B10UnormPack32;
    default:
        break;
    }
    UNREACHABLE_MSG("Unknown format={}", static_cast<u32>(format));
    return {};
}

// bbport: raw copy of an image for BB_FRAME_DUMP_TRIGGER, written once the GPU is done.
static void DumpRaw(const Instance& instance, Scheduler& scheduler, vk::CommandBuffer cmdbuf,
                    vk::Image image, vk::ImageLayout layout, u32 w, u32 h, const char* name,
                    int index) {
    const VkBufferCreateInfo buffer_ci{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                       .size = VkDeviceSize(w) * h * 4,
                                       .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    const VmaAllocationCreateInfo alloc_ci{
        .flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST};
    VkBuffer buffer{};
    VmaAllocation allocation{};
    VmaAllocationInfo info{};
    if (vmaCreateBuffer(instance.GetAllocator(), &buffer_ci, &alloc_ci, &buffer, &allocation,
                        &info) != VK_SUCCESS) {
        return;
    }
    cmdbuf.copyImageToBuffer(image, layout, buffer,
                             vk::BufferImageCopy{.imageSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                                                 .imageExtent = {w, h, 1}});
    const char* dir = std::getenv("BB_DUMP_DIR");
    char path[512];
    std::snprintf(path, sizeof(path), "%s/%s_%03d_%ux%u.raw", dir && *dir ? dir : "out/dump", name,
                  index, w, h);
    scheduler.DeferPriorityOperation([allocator = instance.GetAllocator(), buffer, allocation, info,
                                      size = buffer_ci.size, file = std::string{path}] {
        vmaInvalidateAllocation(allocator, allocation, 0, VK_WHOLE_SIZE);
        if (FILE* f = std::fopen(file.c_str(), "wb")) {
            std::fwrite(info.pMappedData, 1, size, f);
            std::fclose(f);
        }
        vmaDestroyBuffer(allocator, buffer, allocation);
    });
}

Frame* Presenter::PrepareFrame(const Libraries::VideoOut::BufferAttributeGroup& attribute,
                               VAddr cpu_address) {
    // bbport: BB_FRAME_DUMP_TRIGGER=<file>: when the file exists it is removed and this frame's
    // guest display buffer and presented image are written to BB_DUMP_DIR (default out/dump)
    // as raw 32-bit pixels (menus and movies included; the upscaler dumps scene frames only).
    static const char* frame_dump_trigger = std::getenv("BB_FRAME_DUMP_TRIGGER");
    static int frame_dump_index = 0;
    // audit 2026-12-05: the trigger file is looked for at most twice a second (was every frame)
    static auto next_dump_probe = std::chrono::steady_clock::time_point{};
    bool frame_dump = false;
    if (frame_dump_trigger && std::chrono::steady_clock::now() >= next_dump_probe) {
        next_dump_probe = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        frame_dump = std::remove(frame_dump_trigger) == 0;
    }
    // bbport: scaled upscaler presets: the output-size display buffer drawn by the port.
    TemporalUpscaler::Display display{};
    const bool upscaled = rasterizer->GetUpscaler().DisplayOverride(cpu_address, display);
    VideoCore::ImageId image_id{};
    if (!upscaled) {
        auto desc = VideoCore::TextureCache::ImageDesc{attribute, cpu_address};
        image_id = texture_cache.FindImage(desc);
        texture_cache.UpdateImage(image_id);
    }

    const int option463 = AdaptiveOption();
    const auto& flow463 = Flow443::Read();
    const bool adaptive463 = Adaptive463::Enabled(option463,
        !FrameGenerator::EnvWanted() && flow463.active, Queue429::Mode(),
        flow463.hz1000, static_cast<unsigned>(present_frames.size()));
    static thread_local Adaptive463::Producer producer463;
    if (adaptive463) producer463.Before(free_mutex, free_cv, free_queue);
    Frame* frame = GetRenderFrame();
    if (adaptive463) {
        auto& p = producer463;
        p.Granted();
        if (p.n >= 120) {
            std::printf("XsAdapt463 tick=%llu n=%u target5=%u held5=%u fallback=%u switches=%u slow=%u work_max_us=%lld\n",
                (unsigned long long)BbProcessMemory::TickMilliseconds(), p.n,
                p.target5, p.held5, p.misses, p.switches, p.urgent, p.workMax);
            p.ClearStats();
        }
    }

    const auto frame_subresources = vk::ImageSubresourceRange{
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .baseMipLevel = 0,
        .levelCount = 1,
        .baseArrayLayer = 0,
        .layerCount = VK_REMAINING_ARRAY_LAYERS,
    };

    const auto pre_barrier = vk::ImageMemoryBarrier2{
        .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentRead,
        .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .image = frame->image,
        .subresourceRange{frame_subresources},
    };

    draw_scheduler.EndRendering();
    const auto cmdbuf = draw_scheduler.CommandBuffer();
    cmdbuf.pipelineBarrier2(vk::DependencyInfo{
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &pre_barrier,
    });

    VideoCore::ImageViewInfo view_info{};
    view_info.format = GetFrameViewFormat(attribute.attrib.pixel_format);
    // Exclude alpha from output frame to avoid blending with UI.
    view_info.mapping.a = vk::ComponentSwizzle::eOne;

    vk::ImageView image_view{};
    vk::Extent2D image_size{};
    if (upscaled) {
        const auto device = instance.GetDevice();
        image_view = Check(device.createImageView({
            .image = display.image,
            .viewType = vk::ImageViewType::e2D,
            .format = view_info.format,
            .components = {vk::ComponentSwizzle::eIdentity, vk::ComponentSwizzle::eIdentity,
                           vk::ComponentSwizzle::eIdentity, vk::ComponentSwizzle::eOne},
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        }));
        draw_scheduler.DeferOperation([device, image_view] { device.destroyImageView(image_view); });
        image_size = vk::Extent2D{display.width, display.height};
        const vk::ImageMemoryBarrier2 to_read{
            .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
            .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eShaderRead,
            .oldLayout = vk::ImageLayout::eGeneral,
            .newLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
            .image = display.image,
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        };
        cmdbuf.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &to_read});
    } else {
        auto& image = texture_cache.GetImage(image_id);
        if (frame_dump) {
            runtime.Transit(&image, vk::ImageLayout::eTransferSrcOptimal,
                            vk::PipelineStageFlagBits2::eTransfer, vk::AccessFlagBits2::eTransferRead);
            runtime.FlushBarriers();
            DumpRaw(instance, draw_scheduler, cmdbuf, image.GetImage(),
                    vk::ImageLayout::eTransferSrcOptimal, image.info.size.width,
                    image.info.size.height, "display", frame_dump_index);
        }
        image_view = *image.FindView(view_info).image_view;
        image_size = vk::Extent2D{image.info.size.width, image.info.size.height};
        runtime.Transit(&image, vk::ImageLayout::eShaderReadOnlyOptimal,
                        vk::PipelineStageFlagBits2::eFragmentShader,
                        vk::AccessFlagBits2::eShaderRead);
        runtime.FlushBarriers();
    }
    expected_ratio = static_cast<float>(image_size.width) / static_cast<float>(image_size.height);

    image_view = fsr_pass.Render(draw_scheduler, cmdbuf, image_view, image_size, {frame->width, frame->height},
                                 fsr_settings, frame->is_hdr);

    // Vulkan has no sRGB variant of the 10-bit format, so an A2R10G10B10Srgb buffer reaches
    // the post process pass still sRGB encoded and has to be decoded there instead.
    pp_settings.srgb_input =
        attribute.attrib.pixel_format == Libraries::VideoOut::PixelFormat::A2R10G10B10Srgb;
    pp_pass.Render(draw_scheduler, cmdbuf, image_view, image_size, *frame, pp_settings);
    // XStation 2026-12-01: frame generation: the frame between the previous frame and this one.
    g_generated[frame->id % g_generated.size()].count = 0;
    if (g_fg) {
        if (frame->is_hdr) {
            g_fg->Skip();
        } else {
            const bool have = BbEnsureGenerated(instance, frame->id, frame->width, frame->height);
            const auto& g = g_generated[frame->id % g_generated.size()];
            const std::array<FrameGenerator::Output, 1> outputs{{{g.image, g.view}}};
            g_generated[frame->id % g_generated.size()].count = g_fg->Generate(
                cmdbuf, frame->image,
                vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferDst |
                    vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eSampled,
                frame->width, frame->height,
                std::span<const FrameGenerator::Output>{outputs.data(), have ? 1u : 0u});
        }
    }
    if (frame_dump) {
        // The presented image as the swapchain blit reads it (General after the pass).
        const vk::MemoryBarrier2 done{.srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
                                      .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
                                      .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
                                      .dstAccessMask = vk::AccessFlagBits2::eTransferRead};
        cmdbuf.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &done});
        DumpRaw(instance, draw_scheduler, cmdbuf, frame->image, vk::ImageLayout::eGeneral,
                frame->width, frame->height, "output", frame_dump_index);
        std::printf("Frame capture requested: index=%d width=%u height=%u output_format=%s\n",
                    frame_dump_index, frame->width, frame->height,
                    vk::to_string(swapchain.GetSurfaceFormat().format).c_str());
        ++frame_dump_index;
    }

    // Flush frame creation commands.
    frame->ready_semaphore = draw_scheduler.GetWorkSemaphore()->Handle();
    frame->ready_tick = draw_scheduler.CurrentTick();
    SubmitInfo info{};
    draw_scheduler.Flush(info);

    // bbport: the GPU command thread runs at most BB_FRAMES_AHEAD (default 1) guest frames
    // ahead of the GPU: it waits here for the frame that many flips back. When the GPU is the
    // bottleneck it finishes frames at an even rate; without this bound the command thread ran
    // ahead and then blocked wherever a resource ran out, so flips (and the guest's frame
    // timing) came in bursts: 12.5/25 ms alternation at 80 FPS. 0 turns it off.
    static const u32 frames_ahead = [] {
        const char* env = std::getenv("BB_FRAMES_AHEAD");
        return env ? u32(std::max(0, std::atoi(env))) : 1u;
    }();
    if (frames_ahead) {
        recent_frame_ticks.push_back(frame->ready_tick);
        while (recent_frame_ticks.size() > frames_ahead) {
            const u64 tick = recent_frame_ticks.front();
            recent_frame_ticks.pop_front();
            if (recent_frame_ticks.size() == frames_ahead) {
                draw_scheduler.Wait(tick);
            }
        }
    }
    // 0.1.4.430: hand this frame over once the last presented one is in the screen buffer.
    if (!Flow443::Read().active || FrameGenerator::EnvWanted()) Pace430::Wait();
    return frame;
}

Frame* Presenter::PrepareBlankFrame(bool present_thread) {
    // Request a free presentation frame.
    Frame* frame = GetRenderFrame();
    g_generated[frame->id % g_generated.size()].count = 0; // XStation 2026-12-01: no generated frame

    auto& scheduler = present_thread ? present_scheduler : draw_scheduler;
    scheduler.EndRendering();

    const auto cmdbuf = scheduler.CommandBuffer();

    constexpr vk::ImageSubresourceRange simple_subresource = {
        .aspectMask = vk::ImageAspectFlagBits::eColor,
        .levelCount = 1,
        .layerCount = 1,
    };
    const auto pre_barrier = vk::ImageMemoryBarrier2{
        .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentRead,
        .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .image = frame->image,
        .subresourceRange = simple_subresource,
    };

    const auto post_barrier = vk::ImageMemoryBarrier2{
        .srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eFragmentShader,
        .dstAccessMask = vk::AccessFlagBits2::eShaderRead,
        .oldLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .newLayout = vk::ImageLayout::eGeneral,
        .image = frame->image,
        .subresourceRange = simple_subresource,
    };

    vk::RenderingAttachmentInfo attachment = {
        .imageView = frame->image_view,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eClear,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    if(const char* smoke=std::getenv("BB_PRESENTATION_SMOKE");smoke && smoke[0]=='1')
        attachment.clearValue=vk::ClearValue{vk::ClearColorValue{std::array<float,4>{0.08f,0.25f,0.65f,1.0f}}};
    const vk::RenderingInfo rendering_info = {
        .renderArea =
            {
                .extent = {frame->width, frame->height},
            },
        .layerCount = 1,
        .colorAttachmentCount = 1u,
        .pColorAttachments = &attachment,
    };

    cmdbuf.pipelineBarrier2(vk::DependencyInfo{
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &pre_barrier,
    });

    cmdbuf.beginRendering(rendering_info);
    cmdbuf.endRendering();

    cmdbuf.pipelineBarrier2(vk::DependencyInfo{
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &post_barrier,
    });

    // Flush frame creation commands.
    frame->ready_semaphore = scheduler.GetWorkSemaphore()->Handle();
    frame->ready_tick = scheduler.CurrentTick();
    SubmitInfo info{};
    scheduler.Flush(info);
    return frame;
}

void Presenter::Present(Frame* frame, bool is_reusing_frame, bool is_game_frame) {
    // Budget image availability against the next display deadline. Never hold a
    // swapchain image while waiting for an earlier present fence (modes 3/4).
    const bool pace461 = !FrameGenerator::EnvWanted();
    const bool regular461 = pace461 && !is_reusing_frame && is_game_frame &&
                            window.GetWidth() && window.GetHeight();
    const bool after461 = regular461 && Queue429::Mode() == '2' &&
                          Flow443::Read().active && Flow443::Read().hz1000 != 0;
    if (pace461 && !after461) Flow443::OnPresent(regular461);
    if(is_reusing_frame) ++XsFlip::redrawn;
    else if(!is_game_frame) ++XsFlip::blank;
    // Free the frame for reuse
    const auto free_frame = [&] {
        // Both ordinary frames and borrowed redraw slots are returned once.
        std::scoped_lock fl{free_mutex};
        last_submit_frame = frame;
        free_queue.push(frame);
        free_cv.notify_one();
    };

    // bbport: a minimized window has no pixels on Windows (0x0); keep the swapchain and skip
    // presenting until the window is restored.
    if (window.GetWidth() == 0 || window.GetHeight() == 0) {
        free_frame();
        return;
    }

    // Recreate the swapchain if the window was resized.
    if (window.GetWidth() != swapchain.GetWidth() || window.GetHeight() != swapchain.GetHeight()) {
        swapchain.Recreate(window.GetWidth(), window.GetHeight());
    }

    // XStation 2026-12-01: one image to the swapchain. `last`: the game's frame (resets and signals the
    // frame's fence, the flicker and stall heartbeats); otherwise its generated frame, shown before it.
    const auto present_image = [&](vk::Image source, bool last) -> bool {
        if(last) XsFlip::current.acquire=XsFlip::now();
        const auto begin460 = last ? XsFlip::current.acquire : 0;
        if (!swapchain.AcquireNextImage()) {
            swapchain.Recreate(window.GetWidth(), window.GetHeight());
            if (!swapchain.AcquireNextImage()) {
                // User resizes the window too fast and GPU can't keep up. Skip this frame.
                if (last && after461) Flow443::OnPresent(false);
                LOG_WARNING(Render_Vulkan, "Skipping frame!");
                return false;
            }
        }

        // Reset fence for queue submission. Do it here instead of GetRenderFrame() because we may
        // skip frame because of slow swapchain recreation. If a frame skip occurs, we skip signal
        // the frame's present fence and future GetRenderFrame() call will hang waiting for this frame.
        const auto acquired460 = last ? XsFlip::now() : 0;
        if (last && after461) Flow443::OnPresent(true);
        const auto paced461 = last && after461 ? XsFlip::now() : acquired460;
        auto overlay460 = paced461;
        if (last && !UsePresentTimeline()) {
            const auto reset_result = instance.GetDevice().resetFences(frame->present_done);
            ASSERT_MSG(reset_result == vk::Result::eSuccess,
                       "Unexpected error resetting present done fence: {}", vk::to_string(reset_result));
        }

        // bbport: the game frame is blitted (letterboxed) straight into the swapchain image.
        const vk::Image swapchain_image = swapchain.Image();
        auto& scheduler = present_scheduler;
        const auto cmdbuf = scheduler.CommandBuffer();

        if (EmulatorSettings.IsVkHostMarkersEnabled()) {
            cmdbuf.beginDebugUtilsLabelEXT(vk::DebugUtilsLabelEXT{
                .pLabelName = last ? "Present" : "Present generated",
            });
        }

        {
            const vk::Extent2D extent = swapchain.GetExtent();
            SetExpectedGameSize(s32(extent.width), s32(extent.height));
            const vk::ImageSubresourceRange color_range{
                .aspectMask = vk::ImageAspectFlagBits::eColor,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = VK_REMAINING_ARRAY_LAYERS,
            };
            const std::array pre_barriers{
                vk::ImageMemoryBarrier{
                    .srcAccessMask = vk::AccessFlagBits::eNone,
                    .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
                    .oldLayout = vk::ImageLayout::eUndefined,
                    .newLayout = vk::ImageLayout::eTransferDstOptimal,
                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .image = swapchain_image,
                    .subresourceRange = color_range,
                },
                vk::ImageMemoryBarrier{
                    .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite |
                                     vk::AccessFlagBits::eShaderWrite,
                    .dstAccessMask = vk::AccessFlagBits::eTransferRead,
                    .oldLayout = vk::ImageLayout::eGeneral,
                    .newLayout = vk::ImageLayout::eTransferSrcOptimal,
                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .image = source,
                    .subresourceRange = color_range,
                },
            };
            cmdbuf.pipelineBarrier(vk::PipelineStageFlagBits::eAllCommands,
                                   vk::PipelineStageFlagBits::eTransfer, vk::DependencyFlagBits::eByRegion,
                                   {}, {}, pre_barriers);
            const vk::ClearColorValue black{std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f}};
            cmdbuf.clearColorImage(swapchain_image, vk::ImageLayout::eTransferDstOptimal, black, color_range);
            const vk::MemoryBarrier clear_done{
                .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
                .dstAccessMask = vk::AccessFlagBits::eTransferWrite,
            };
            cmdbuf.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eTransfer,
                                   vk::DependencyFlagBits::eByRegion, clear_done, {}, {});
            cmdbuf.blitImage(source, vk::ImageLayout::eTransferSrcOptimal, swapchain_image,
                             vk::ImageLayout::eTransferDstOptimal,
                             MakeImageBlitFit(frame->width, frame->height, extent.width, extent.height),
                             vk::Filter::eLinear);
            if (last) {
                BbFlicker::Record(instance, scheduler, cmdbuf, frame->image, frame->width, frame->height,
                                  is_reusing_frame, is_game_frame, frame->id, frame->ready_tick);
            }
            // bbport: the settings menu / FPS counter over the frame, at display resolution.
            const bool overlay = BbOverlay::Visible();
            const std::array post_barriers{
                vk::ImageMemoryBarrier{
                    .srcAccessMask = vk::AccessFlagBits::eTransferWrite,
                    .dstAccessMask = overlay ? vk::AccessFlagBits::eColorAttachmentRead |
                                                   vk::AccessFlagBits::eColorAttachmentWrite
                                             : vk::AccessFlagBits::eNone,
                    .oldLayout = vk::ImageLayout::eTransferDstOptimal,
                    .newLayout = overlay ? vk::ImageLayout::eColorAttachmentOptimal
                                         : vk::ImageLayout::ePresentSrcKHR,
                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .image = swapchain_image,
                    .subresourceRange = color_range,
                },
                vk::ImageMemoryBarrier{
                    .srcAccessMask = vk::AccessFlagBits::eTransferRead,
                    .dstAccessMask = vk::AccessFlagBits::eColorAttachmentWrite |
                                     vk::AccessFlagBits::eShaderWrite,
                    .oldLayout = vk::ImageLayout::eTransferSrcOptimal,
                    .newLayout = vk::ImageLayout::eGeneral,
                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .image = source,
                    .subresourceRange = color_range,
                },
            };
            cmdbuf.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer,
                                   vk::PipelineStageFlagBits::eAllCommands,
                                   vk::DependencyFlagBits::eByRegion, {}, {}, post_barriers);
            if (last) overlay460 = XsFlip::now();
            if (!overlay) BbOverlay::PresentStats(extent); // present_stats.py 2026-11-27
            if (overlay) {
                BbOverlay::Render(cmdbuf, swapchain.ImageView(), extent);
                const vk::ImageMemoryBarrier to_present{
                    .srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite,
                    .dstAccessMask = vk::AccessFlagBits::eNone,
                    .oldLayout = vk::ImageLayout::eColorAttachmentOptimal,
                    .newLayout = vk::ImageLayout::ePresentSrcKHR,
                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .image = swapchain_image,
                    .subresourceRange = color_range,
                };
                cmdbuf.pipelineBarrier(vk::PipelineStageFlagBits::eColorAttachmentOutput,
                                       vk::PipelineStageFlagBits::eBottomOfPipe,
                                       vk::DependencyFlagBits::eByRegion, {}, {}, to_present);
            }
        }
        if (EmulatorSettings.IsVkHostMarkersEnabled()) {
            cmdbuf.endDebugUtilsLabelEXT();
        }

        // Flush vulkan commands.
        if(last) XsFlip::current.acquire=XsFlip::now();
        SubmitInfo info{};
        info.AddWait(swapchain.GetImageAcquiredSemaphore());
        info.AddWait(frame->ready_semaphore, frame->ready_tick);
        info.AddSignal(swapchain.GetPresentReadySemaphore());
        if (last) {
            if (!UsePresentTimeline()) info.AddSignal(frame->present_done);
            BbFlicker::Submitted(scheduler.CurrentTick());
            bb_stall_present();
        }
        // SubmitExecution signals this exact scheduler tick once per Flush.
        // Capture it after recording and before submission. Keep the original
        // draw wait intact and publish only after the final blit is submitted.
        const u64 present_tick = scheduler.CurrentTick();
        scheduler.Flush(info);
        if (last && UsePresentTimeline()) {
            frame->ready_semaphore = scheduler.GetWorkSemaphore()->Handle();
            frame->ready_tick = present_tick;
        }

        if(last) XsFlip::current.flush=XsFlip::now();
        // Present to swapchain.
        {
            std::scoped_lock submit_lock{Scheduler::submit_mutex};
            const bool success=swapchain.Present();
            if(last) XsFlip::current.ok=success;
            if (!success && window.GetWidth() != 0 && window.GetHeight() != 0) {
                swapchain.Recreate(window.GetWidth(), window.GetHeight());
            }
        }
        // Split only slow final presents. Leave the existing flip timeline intact.
        if (last && regular461 && XsFlip::current.call && XsFlip::current.acquire - XsFlip::current.call > 20000) {
            const auto& s = XsFlip::current;
            std::printf("XsDisplay461 tick=%llu before=%lld acquire=%lld pace=%lld record=%lld overlay=%lld ready=%llu\n",
                (unsigned long long)BbProcessMemory::TickMilliseconds(),
                begin460 - s.call, acquired460 - begin460, paced461 - acquired460, overlay460 - paced461,
                s.acquire - overlay460, (unsigned long long)s.ready);
        }
        return true;
    };

    // XStation 2026-12-01: frame generation: the generated frame first, the game's own half a game frame
    // later (the generated one belongs to the time before this frame). A frame shown again has none.
    u32 generated = (is_reusing_frame || !g_fg) ? 0 : g_generated[frame->id % g_generated.size()].count;
    const auto start = std::chrono::steady_clock::now();
    if (g_fg && !is_reusing_frame && is_game_frame) {
        const double ms = std::chrono::duration<double, std::milli>(start - g_last_game_present).count();
        if (ms > 1.0 && ms < 100.0) {
            g_game_frame_ms += (ms - g_game_frame_ms) * 0.1;
        }
        g_last_game_present = start;
    }
    // The game must never wait for a generated frame: with every frame in use it is dropped.
    const auto behind = [this] {
        std::scoped_lock lock{free_mutex};
        return free_queue.empty();
    };
    if (generated && behind()) {
        generated = 0;
    }
    u32 shown = 0;
    if (generated && present_image(g_generated[frame->id % g_generated.size()].image, false)) {
        shown = 1;
        const auto at = start + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                    std::chrono::duration<double, std::milli>(g_game_frame_ms / 2.0));
        // The system sleep is coarse: sleep most of the way, then spin.
        constexpr auto spin = std::chrono::microseconds(1500);
        const auto now = std::chrono::steady_clock::now();
        if (at - now > spin) {
            std::this_thread::sleep_for(at - now - spin);
        }
        while (std::chrono::steady_clock::now() < at && !behind()) {
            std::this_thread::yield();
        }
    }
    if (!present_image(frame->image, true)) {
        if (shown) {
            // The frame's fence was not reset and so does not cover the generated frame's blit: it
            // must be done before the frame is drawn again.
            present_scheduler.Finish();
        }
        free_frame();
        return;
    }
    if (g_fg && is_game_frame && !is_reusing_frame) {
        // Frame generation's pacing every 5 seconds (runtime-stdout.log).
        static auto window_start = start;
        static u32 frames = 0, made = 0, shown_total = 0;
        ++frames;
        made += generated ? 1 : 0;
        shown_total += shown;
        const auto end = std::chrono::steady_clock::now();
        const double elapsed = std::chrono::duration<double>(end - window_start).count();
        if (elapsed >= 5.0) {
            std::printf("Frame generation pacing: %.1f game frames/s, %u generated, %u shown, %.1f shown/s, "
                        "interval %.2f ms\n",
                        frames / elapsed, made, shown_total, (frames + shown_total) / elapsed, g_game_frame_ms);
            std::fflush(stdout);
            window_start = end;
            frames = made = shown_total = 0;
        }
    }

    free_frame();
    if (!is_reusing_frame && is_game_frame) {
        DebugState.IncFlipFrameNum();
    }
}

Frame* Presenter::GetRenderFrame() {
    // Wait for free presentation frames
    Frame* frame;
    {
        std::unique_lock lock{free_mutex};
        free_cv.wait(lock, [this] { return !free_queue.empty(); });
        LOG_DEBUG(Render_Vulkan, "Got render frame, remaining {}", free_queue.size() - 1);

        // Take the frame from the queue
        frame = free_queue.front();
        free_queue.pop();
        if (last_submit_frame == frame) last_submit_frame = nullptr;
    }
    WaitForSlot(instance.GetDevice(), present_scheduler, *frame);

    if (frame->width != expected_frame_width || frame->height != expected_frame_height ||
        frame->is_hdr != swapchain.GetHDR()) {
        RecreateFrame(frame, expected_frame_width, expected_frame_height);
    }

    return frame;
}

void Presenter::SetExpectedGameSize(s32 width, s32 height) {
    if (width <= 0 || height <= 0) {
        return; // no surface (minimized window): keep the last frame size
    }
    const float ratio = (float)width / (float)height;

    expected_frame_height = height;
    expected_frame_width = width;
    if (ratio > expected_ratio) {
        expected_frame_width = static_cast<s32>(height * expected_ratio);
    } else {
        expected_frame_height = static_cast<s32>(width / expected_ratio);
    }
}

} // namespace Vulkan
