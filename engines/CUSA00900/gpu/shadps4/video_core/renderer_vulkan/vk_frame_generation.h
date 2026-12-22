// SPDX-License-Identifier: GPL-2.0-or-later
// XStation 2026-12-01: FSR 3.1 frame generation for Bloodborne's v1.81 engine, cut down from the
// TLOU engine's bbport 1.94 vk_frame_generation.h (FSR 3.1 only: no DLSS, no ML-FG, no UI copy).
// Switched on by BB_FRAME_GEN=fsr3 (XStation's "60 FPS" for Bloodborne writes frame-gen.txt; the host
// sets the variable before the engine starts). The game keeps running at 30; one frame is made
// between every two of the game's frames and shown halfway between them.
//  - The depth and motion vectors are taken where the temporal upscaler's trigger dispatch runs
//    (vk_temporal_upscaler.cpp, OnDispatch), with the upscaler on or off: CameraMotion records the
//    camera and object motion into this generator's motion image.
//  - The presenter composes frames in ColorFormat and hands each one to Generate.

#pragma once

#include <array>
#include <chrono>
#include <deque>
#include <memory>
#include <span>

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/texture_cache/image.h"

struct FfxVkFsr3_3_1_6FrameGenerationContext;

namespace Vulkan {

class Instance;
class Scheduler;

/// The game's camera of a frame: near and far planes, vertical field of view (radians).
struct FrameGenCamera {
    float near_plane = 0.1f;
    float far_plane = 3000.0f;
    float vertical_fov = 1.0f;
};

class FrameGenerator {
public:
    /// The format of the frames read and written (the Presenter's frame images while it is on).
    static constexpr vk::Format ColorFormat = vk::Format::eR8G8B8A8Unorm;
    struct Output {
        vk::Image image;
        vk::ImageView view;
    };

    /// BB_FRAME_GEN is fsr3 (or 1 / on): read once.
    static bool EnvWanted();

    FrameGenerator(const Instance& instance, Scheduler& scheduler);
    ~FrameGenerator();

    /// Switched on and not failed.
    [[nodiscard]] bool Wanted() const;
    /// A presented frame without generation (HDR output): the next generation starts over.
    void Skip();

    /// At the upscaler's trigger, render size `w` x `h`: records the copy of the scene depth
    /// (depth aspect view, General layout) and returns the motion vector image to write next
    /// (RG16F storage, General: pixels, previous minus current), or null when off.
    vk::ImageView BeginCapture(vk::CommandBuffer cmdbuf, vk::ImageView depth, u32 w, u32 h);
    /// After the motion vectors are written. `motion_valid` false: no camera this frame.
    void EndCapture(vk::CommandBuffer cmdbuf, std::array<float, 2> jitter, bool motion_valid,
                    FrameGenCamera camera);

    /// The frame was composed into `color` (ColorFormat, General layout, `width` x `height`):
    /// records the generated frame into `outputs[0]` (left in General layout, ready for a
    /// transfer read) and returns how many were made (0 or 1). Zero for frames without a
    /// capture (menus, movies, loading screens).
    u32 Generate(vk::CommandBuffer cmdbuf, vk::Image color, vk::ImageUsageFlags color_usage,
                 u32 width, u32 height, std::span<const Output> outputs);

private:
    void EnsureInputs(u32 w, u32 h);
    void CreatePipeline();
    u32 GenerateFsr3(vk::CommandBuffer cmdbuf, vk::Image color, vk::ImageUsageFlags color_usage,
                     u32 width, u32 height, const Output& output, float frame_ms);
    void DestroyFsr3();
    void Fail(const char* reason);

    const Instance& instance;
    Scheduler& scheduler;
    bool failed = false;

    // Inputs at render size, rewritten every captured frame.
    VideoCore::UniqueImage depth_image;  ///< R32F hardware depth
    VideoCore::UniqueImage motion_image; ///< RG16F pixels, previous - current
    vk::UniqueImageView depth_view, motion_view;
    u32 input_width = 0, input_height = 0;
    vk::UniqueDescriptorSetLayout desc_layout;
    vk::UniquePipelineLayout pipeline_layout;
    vk::UniquePipeline pipeline;

    bool captured = false; ///< BeginCapture ran since the last Generate
    std::array<float, 2> capture_jitter{};
    FrameGenCamera capture_camera{};
    bool reset = true;
    std::chrono::steady_clock::time_point last_generate{};

    // FSR 3.1: the context and the frames it still holds views for until the GPU is done.
    FfxVkFsr3_3_1_6FrameGenerationContext* fsr3 = nullptr;
    u32 fsr3_width = 0, fsr3_height = 0, fsr3_render_width = 0, fsr3_render_height = 0;
    u64 fsr3_frame_id = 0;
    struct Pending {
        u64 frame_id;
        u64 tick;
    };
    std::deque<Pending> fsr3_pending;
};

/// The presenter's generator while frame generation is on (set by the Presenter), read by the
/// temporal upscaler's trigger to capture depth and motion. Null when off.
extern FrameGenerator* g_bb_frame_generator;

} // namespace Vulkan
