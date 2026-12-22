// SPDX-License-Identifier: GPL-2.0-or-later
// XStation 2026-12-01: FSR 3.1 frame generation for Bloodborne's v1.81 engine (see the header).
// Cut down from the TLOU engine's bbport 1.94 vk_frame_generation.cpp: FSR 3.1 only, settings from
// BB_FRAME_GEN instead of BbSettings (whose layout the archive's other objects share), descriptor
// sets through the scheduler's host heap (the Xbox's Dozen has no push descriptors).
#include "video_core/renderer_vulkan/vk_frame_generation.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <vk_mem_alloc.h>

#include "ffx_vk_fsr3_3_1_5_bridge.h"
#include "video_core/host_shaders/frame_gen_inputs_comp.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"

namespace Vulkan {

FrameGenerator* g_bb_frame_generator = nullptr;

namespace {
constexpr vk::ImageUsageFlags InputUsage =
    vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled |
    vk::ImageUsageFlagBits::eTransferDst;
} // namespace

bool FrameGenerator::EnvWanted() {
    static const bool wanted = [] {
        const char* env = std::getenv("BB_FRAME_GEN");
        return env && (std::strcmp(env, "fsr3") == 0 || std::strcmp(env, "1") == 0 ||
                       std::strcmp(env, "on") == 0);
    }();
    return wanted;
}

static u64 g_audit_fg_fail_tick = 0; // audit 2026-12-05
static bool g_audit_fg_freed = true;

FrameGenerator::FrameGenerator(const Instance& instance_, Scheduler& scheduler_)
    : instance{instance_}, scheduler{scheduler_} {
    std::printf("Frame generation: FSR 3.1, 2x (XStation 2026-12-01)\n");
}

FrameGenerator::~FrameGenerator() {
    DestroyFsr3();
}

bool FrameGenerator::Wanted() const {
    return !failed;
}

void FrameGenerator::Skip() {
    captured = false;
    reset = true;
}

void FrameGenerator::CreatePipeline() {
    if (pipeline) {
        return;
    }
    const auto device = instance.GetDevice();
    const std::array<vk::DescriptorSetLayoutBinding, 2> bindings{{
        {0, vk::DescriptorType::eSampledImage, 1, vk::ShaderStageFlagBits::eCompute},
        {1, vk::DescriptorType::eStorageImage, 1, vk::ShaderStageFlagBits::eCompute},
    }};
    desc_layout = Check(device.createDescriptorSetLayoutUnique({
        .flags = vk::DescriptorSetLayoutCreateFlags{},
        .bindingCount = u32(bindings.size()),
        .pBindings = bindings.data(),
    }));
    const vk::PushConstantRange push{vk::ShaderStageFlagBits::eCompute, 0, 2 * sizeof(float)};
    pipeline_layout = Check(device.createPipelineLayoutUnique({
        .setLayoutCount = 1,
        .pSetLayouts = &*desc_layout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push,
    }));
    const auto module = CompileSPV(FRAME_GEN_INPUTS_COMP, device);
    pipeline = Check(device.createComputePipelineUnique(
        {}, vk::ComputePipelineCreateInfo{
                .stage = {.stage = vk::ShaderStageFlagBits::eCompute,
                          .module = module,
                          .pName = "main"},
                .layout = *pipeline_layout,
            }));
    device.destroyShaderModule(module);
}

void FrameGenerator::EnsureInputs(u32 w, u32 h) {
    if (depth_image && input_width == w && input_height == h) {
        return;
    }
    // The previous frame's generation may still read the old images.
    scheduler.WaitSubmitted();
    const auto device = instance.GetDevice();
    const auto make = [&](VideoCore::UniqueImage& image, vk::UniqueImageView& view,
                          vk::Format format) {
        view.reset();
        image = VideoCore::UniqueImage(device, instance.GetAllocator());
        image.Create(vk::ImageCreateInfo{
            .imageType = vk::ImageType::e2D,
            .format = format,
            .extent = {w, h, 1},
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = vk::SampleCountFlagBits::e1,
            .tiling = vk::ImageTiling::eOptimal,
            .usage = InputUsage,
            .initialLayout = vk::ImageLayout::eUndefined,
        });
        view = Check(device.createImageViewUnique({
            .image = vk::Image(image),
            .viewType = vk::ImageViewType::e2D,
            .format = format,
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        }));
    };
    make(depth_image, depth_view, vk::Format::eR32Sfloat);
    make(motion_image, motion_view, vk::Format::eR16G16Sfloat);
    input_width = w;
    input_height = h;
    reset = true;
    std::printf("Frame generation: depth and motion inputs %ux%u\n", w, h);
}

vk::ImageView FrameGenerator::BeginCapture(vk::CommandBuffer cmdbuf, vk::ImageView depth, u32 w,
                                           u32 h) {
    if (!Wanted() || !depth || !w || !h) {
        return {};
    }
    CreatePipeline();
    EnsureInputs(w, h);
    // Last frame's contents are not needed.
    std::array<vk::ImageMemoryBarrier2, 2> to_write{};
    for (u32 i = 0; i < 2; ++i) {
        to_write[i] = {
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eShaderRead,
            .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
            .dstAccessMask = vk::AccessFlagBits2::eShaderWrite,
            .oldLayout = vk::ImageLayout::eUndefined,
            .newLayout = vk::ImageLayout::eGeneral,
            .image = i == 0 ? vk::Image(depth_image) : vk::Image(motion_image),
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        };
    }
    cmdbuf.pipelineBarrier2({.imageMemoryBarrierCount = 2, .pImageMemoryBarriers = to_write.data()});
    const vk::DescriptorImageInfo depth_info{.imageView = depth,
                                             .imageLayout = vk::ImageLayout::eGeneral};
    const vk::DescriptorImageInfo depth_out{.imageView = *depth_view,
                                            .imageLayout = vk::ImageLayout::eGeneral};
    const std::array<vk::WriteDescriptorSet, 2> writes{{
        {.dstBinding = 0, .descriptorCount = 1, .descriptorType = vk::DescriptorType::eSampledImage,
         .pImageInfo = &depth_info},
        {.dstBinding = 1, .descriptorCount = 1, .descriptorType = vk::DescriptorType::eStorageImage,
         .pImageInfo = &depth_out},
    }};
    const std::array<float, 2> size{float(w), float(h)};
    cmdbuf.bindPipeline(vk::PipelineBindPoint::eCompute, *pipeline);
    scheduler.BindHostDescriptors(cmdbuf, vk::PipelineBindPoint::eCompute, *pipeline_layout,
                                  *desc_layout, writes);
    cmdbuf.pushConstants(*pipeline_layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(size),
                         size.data());
    cmdbuf.dispatch((w + 7) / 8, (h + 7) / 8, 1);
    return *motion_view;
}

void FrameGenerator::EndCapture(vk::CommandBuffer cmdbuf, std::array<float, 2> jitter,
                                bool motion_valid, FrameGenCamera camera) {
    std::array<vk::ImageMemoryBarrier2, 2> to_read{};
    for (u32 i = 0; i < 2; ++i) {
        to_read[i] = {
            .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
            .srcAccessMask = vk::AccessFlagBits2::eShaderWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eShaderRead,
            .oldLayout = vk::ImageLayout::eGeneral,
            .newLayout = vk::ImageLayout::eGeneral,
            .image = i == 0 ? vk::Image(depth_image) : vk::Image(motion_image),
            .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
        };
    }
    cmdbuf.pipelineBarrier2({.imageMemoryBarrierCount = 2, .pImageMemoryBarriers = to_read.data()});
    if (!motion_valid) {
        reset = true; // no camera this frame: the frames are not related
    }
    captured = true;
    capture_jitter = jitter;
    if (camera.near_plane > 0.0f && camera.far_plane > camera.near_plane &&
        camera.vertical_fov > 0.0f) {
        capture_camera = camera;
    }
}

u32 FrameGenerator::Generate(vk::CommandBuffer cmdbuf, vk::Image color,
                             vk::ImageUsageFlags color_usage, u32 width, u32 height,
                             std::span<const Output> outputs) {
    const auto now = std::chrono::steady_clock::now();
    float frame_ms = std::chrono::duration<float, std::milli>(now - last_generate).count();
    last_generate = now;
    if (!(frame_ms > 0.0f && frame_ms < 200.0f)) {
        frame_ms = 33.3f;
    }
    // Views the FSR 3.1 context took for frames the GPU has finished.
    while (fsr3 && !fsr3_pending.empty() && scheduler.IsFree(fsr3_pending.front().tick)) {
        ffxVkFsr3_3_1_6FrameGenerationContextRetireFrame(fsr3, fsr3_pending.front().frame_id);
        fsr3_pending.pop_front();
    }
    // audit 2026-12-05: a failed generator gives its memory back once the GPU is past the error.
    if (failed && !g_audit_fg_freed && scheduler.IsFree(g_audit_fg_fail_tick)) {
        g_audit_fg_freed = true;
        DestroyFsr3();
        depth_view.reset();
        motion_view.reset();
        depth_image = VideoCore::UniqueImage();
        motion_image = VideoCore::UniqueImage();
        input_width = input_height = 0;
        std::printf("Frame generation: freed its context and inputs after the error\n");
    }
    const bool had_capture = captured;
    captured = false;
    if (!Wanted() || !had_capture || outputs.empty() || !width || !height) {
        // A frame without the game's scene (menu, movie, loading): start over afterwards.
        reset = true;
        return 0;
    }
    // The composed frame is read by compute after the post pass wrote it.
    const vk::ImageMemoryBarrier2 color_ready{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite |
                         vk::AccessFlagBits2::eShaderWrite | vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .dstAccessMask = vk::AccessFlagBits2::eShaderRead,
        .oldLayout = vk::ImageLayout::eGeneral,
        .newLayout = vk::ImageLayout::eGeneral,
        .image = color,
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
    };
    cmdbuf.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &color_ready});
    // The output's previous contents (presented already) are not needed.
    vk::ImageMemoryBarrier2 to_write{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eNone,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .dstAccessMask = vk::AccessFlagBits2::eShaderWrite | vk::AccessFlagBits2::eShaderRead,
        .oldLayout = vk::ImageLayout::eUndefined,
        .newLayout = vk::ImageLayout::eGeneral,
        .image = outputs[0].image,
        .subresourceRange = {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1},
    };
    cmdbuf.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &to_write});
    const u32 generated = GenerateFsr3(cmdbuf, color, color_usage, width, height, outputs[0], frame_ms);
    if (generated) {
        reset = false;
        // Presented after this submission: the writes go to the transfer that copies them.
        vk::ImageMemoryBarrier2 written = to_write;
        written.srcStageMask = vk::PipelineStageFlagBits2::eAllCommands;
        written.srcAccessMask = vk::AccessFlagBits2::eShaderWrite;
        written.dstStageMask = vk::PipelineStageFlagBits2::eAllCommands;
        written.dstAccessMask = vk::AccessFlagBits2::eTransferRead;
        written.oldLayout = vk::ImageLayout::eGeneral;
        cmdbuf.pipelineBarrier2({.imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &written});
    } else {
        reset = true;
    }
    return generated;
}

void FrameGenerator::DestroyFsr3() {
    if (!fsr3) {
        return;
    }
    scheduler.WaitSubmitted();
    ffxVkFsr3_3_1_6FrameGenerationContextRetireFrame(fsr3, fsr3_frame_id);
    ffxVkFsr3_3_1_6FrameGenerationContextDestroy(fsr3);
    fsr3 = nullptr;
    fsr3_pending.clear();
}

u32 FrameGenerator::GenerateFsr3(vk::CommandBuffer cmdbuf, vk::Image color,
                                 vk::ImageUsageFlags color_usage, u32 width, u32 height,
                                 const Output& output, float frame_ms) {
    if (fsr3 && (fsr3_width != width || fsr3_height != height ||
                 fsr3_render_width != input_width || fsr3_render_height != input_height)) {
        DestroyFsr3();
    }
    if (!fsr3) {
        const FfxVkFsr3_3_1_6FrameGenerationCreateInfo create{
            .physicalDevice = instance.GetPhysicalDevice(),
            .device = instance.GetDevice(),
            .maxRenderWidth = input_width,
            .maxRenderHeight = input_height,
            .displayWidth = width,
            .displayHeight = height,
            .colorFormat = static_cast<VkFormat>(ColorFormat),
        };
        if (ffxVkFsr3_3_1_6FrameGenerationContextCreate(&create, &fsr3) !=
            FFX_VK_FSR3_3_1_6_FRAMEGEN_OK) {
            fsr3 = nullptr;
            Fail("FSR 3.1 frame generation context creation failed");
            return 0;
        }
        fsr3_width = width;
        fsr3_height = height;
        fsr3_render_width = input_width;
        fsr3_render_height = input_height;
        reset = true;
        FfxVkFsr3_3_1_6FrameGenerationMemoryUsage usage{};
        ffxVkFsr3_3_1_6FrameGenerationContextGetMemoryUsage(fsr3, &usage);
        std::printf("Frame generation: FSR 3.1 %ux%u (depth and motion %ux%u), %.1f MB\n", width,
                    height, input_width, input_height, usage.totalUsageInBytes / 1e6);
    }
    const auto image = [](vk::Image handle, vk::Format format, u32 w, u32 h,
                          vk::ImageUsageFlags usage) {
        return FfxVkFsr3_3_1_6FrameGenerationImage{
            .image = handle,
            .format = static_cast<VkFormat>(format),
            .width = w,
            .height = h,
            .layout = VK_IMAGE_LAYOUT_GENERAL,
            .usage = static_cast<VkImageUsageFlags>(usage),
        };
    };
    const u64 id = ++fsr3_frame_id;
    FfxVkFsr3_3_1_6FrameGenerationPrepareInfo prepare{
        .commandBuffer = cmdbuf,
        .color = image(color, ColorFormat, width, height, color_usage),
        .depth = image(depth_image, vk::Format::eR32Sfloat, input_width, input_height, InputUsage),
        .motionVectors =
            image(motion_image, vk::Format::eR16G16Sfloat, input_width, input_height, InputUsage),
        .renderWidth = input_width,
        .renderHeight = input_height,
        .jitterOffsetX = capture_jitter[0],
        .jitterOffsetY = capture_jitter[1],
        .motionVectorScaleX = 1.0f,
        .motionVectorScaleY = 1.0f,
        .frameTimeMilliseconds = frame_ms,
        .minLuminance = 0.0f,
        .maxLuminance = 1.0f,
        .transferFunction = FFX_VK_FSR3_3_1_6_FRAMEGEN_TRANSFER_SRGB,
        .cameraNear = capture_camera.near_plane,
        .cameraFar = capture_camera.far_plane,
        .viewSpaceToMeters = 1.0f,
        .cameraVerticalFovRadians = capture_camera.vertical_fov,
        .cameraPosition = {0.0f, 0.0f, 0.0f},
        .cameraUp = {0.0f, 1.0f, 0.0f},
        .cameraRight = {1.0f, 0.0f, 0.0f},
        .cameraForward = {0.0f, 0.0f, 1.0f},
        .frameId = id,
        .reset = reset ? VK_TRUE : VK_FALSE,
    };
    if (ffxVkFsr3_3_1_6FrameGenerationContextRecordPrepare(fsr3, &prepare) !=
        FFX_VK_FSR3_3_1_6_FRAMEGEN_OK) {
        fsr3_pending.push_back({id, scheduler.CurrentTick()});
        Fail("FSR 3.1 frame generation (prepare) failed");
        return 0;
    }
    const FfxVkFsr3_3_1_6FrameGenerationDispatchInfo dispatch{
        .commandBuffer = cmdbuf,
        .color = prepare.color,
        .output = image(output.image, ColorFormat, width, height,
                        InputUsage | vk::ImageUsageFlagBits::eTransferSrc),
        .distortionField = {},
        .displayWidth = width,
        .displayHeight = height,
        .frameTimeMilliseconds = frame_ms,
        .cameraNear = prepare.cameraNear,
        .cameraFar = prepare.cameraFar,
        .viewSpaceToMeters = 1.0f,
        .cameraVerticalFovRadians = capture_camera.vertical_fov,
        .minLuminance = 0.0f,
        .maxLuminance = 1.0f,
        .transferFunction = FFX_VK_FSR3_3_1_6_FRAMEGEN_TRANSFER_SRGB,
        .frameId = id,
        .reset = prepare.reset,
    };
    const auto result = ffxVkFsr3_3_1_6FrameGenerationContextRecordDispatch(fsr3, &dispatch);
    fsr3_pending.push_back({id, scheduler.CurrentTick()});
    if (result != FFX_VK_FSR3_3_1_6_FRAMEGEN_OK) {
        Fail("FSR 3.1 frame generation (dispatch) failed");
        return 0;
    }
    return 1;
}

void FrameGenerator::Fail(const char* reason) {
    std::printf("Frame generation: %s; switched off\n", reason);
    failed = true;
    g_audit_fg_fail_tick = scheduler.CurrentTick(); // audit 2026-12-05: free after the GPU passes it
    g_audit_fg_freed = false;
    reset = true;
}

} // namespace Vulkan
