// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/texture_cache/image.h"
#include "video_core/texture_cache/image_info.h"
#include "video_core/texture_cache/image_view.h"
#include "video_core/texture_cache/tile_manager.h"

#include "video_core/host_shaders/tiling_macro_128_comp.h"
#include "video_core/host_shaders/tiling_macro_16_comp.h"
#include "video_core/host_shaders/tiling_macro_32_comp.h"
#include "video_core/host_shaders/tiling_macro_64_comp.h"
#include "video_core/host_shaders/tiling_macro_8_comp.h"
#include "video_core/host_shaders/tiling_macro_96_comp.h"
#include "video_core/host_shaders/tiling_micro_128_comp.h"
#include "video_core/host_shaders/tiling_micro_16_comp.h"
#include "video_core/host_shaders/tiling_micro_32_comp.h"
#include "video_core/host_shaders/tiling_micro_64_comp.h"
#include "video_core/host_shaders/tiling_micro_8_comp.h"
#include "video_core/host_shaders/tiling_micro_8_portable_comp.h"
#include "video_core/host_shaders/tiling_macro_8_portable_comp.h"
#include "video_core/host_shaders/tiling_micro_96_comp.h"

#include <magic_enum/magic_enum.hpp>
#include <vk_mem_alloc.h>

#include <vulkan/vulkan_format_traits.hpp>
namespace Vulkan::RowUpload {
int Mode();
void Note(u32 rows, u32 saved, u64 padding);
}

namespace VideoCore {
#include "upload_pitch_spv.h"

struct TilingInfo {
    u32 bank_swizzle;
    u32 num_slices;
    u32 num_mips;
    std::array<ImageInfo::MipInfo, 16> mips;
};

// SPDX-License-Identifier: GPL-2.0-or-later
// Keep guest addressing, mip indexing and dispatch dimensions unchanged.
// Only the linear result is padded. The original method remains compact.
struct LinearUpload {
    TilingInfo original;
    std::array<u32, 16> extra_base;
    std::array<u32, 16> extra_pitch;
};
static_assert(offsetof(LinearUpload, extra_base) == 268);
static_assert(offsetof(LinearUpload, extra_pitch) == 332);
static_assert(sizeof(LinearUpload) == 396);

static bool HasPaddedKernel(u32 bits) {
    return (bits == 32 || bits == 64 || bits == 128) && (Vulkan::RowUpload::Mode() & 1);
}

static u64 SetUploadPitch(LinearUpload& data, const ImageInfo& info,
                          std::span<vk::BufferImageCopy> copies) {
    const auto& src = data.original;
    const u64 original = info.guest_size;
    if (copies.empty() || !info.props.is_tiled || info.props.is_volume || info.num_samples != 1 ||
        src.num_slices != 1 || !src.num_mips || src.num_mips > 16 || copies.size() > src.num_mips ||
        original > 32u * 1024 * 1024 || info.pixel_format == vk::Format::eUndefined) {
        return original;
    }
    const auto block = vk::blockExtent(info.pixel_format);
    const u32 w = info.props.is_block ? 4 : 1;
    const u32 bytes = info.num_bits / 8;
    if (block[0] != w || block[1] != w || block[2] != 1 ||
        vk::blockSize(info.pixel_format) != bytes || original % (64 * bytes)) {
        return original;
    }

    // Mips omitted by a hash match or host_skip still consume space. Match the
    // copies by guest offset, never by their potentially shifted mip number.
    const auto align = [](u64 v, u64 n) { return (v + n - 1) & ~(n - 1); };
    u64 cursor = 0, padded = 0;
    u32 next = 0, rows = 0, saved = 0;
    std::array<u32, 16> indices{};
    for (u32 i = 0; i < src.num_mips; ++i) {
        const auto& m = src.mips[i];
        if (m.offset != cursor || !m.pitch || !m.height || m.pitch > 32768 ||
            m.height > 32768 || m.size != u64(m.pitch) * m.height * bytes) {
            return original;
        }
        const u32 stride = m.pitch * bytes;
        if (next < copies.size() && copies[next].bufferOffset == cursor) {
            const auto& c = copies[next];
            if (c.imageSubresource.layerCount != 1 || c.imageSubresource.baseArrayLayer != 0 ||
                c.imageSubresource.aspectMask != vk::ImageAspectFlagBits::eColor ||
                c.imageExtent.depth != 1 || c.imageOffset.x || c.imageOffset.y || c.imageOffset.z ||
                !c.imageExtent.width || !c.imageExtent.height || c.bufferRowLength != m.pitch * w ||
                c.bufferImageHeight != m.height * w || c.imageExtent.width > c.bufferRowLength ||
                c.imageExtent.height > c.bufferImageHeight) {
                return original;
            }
            indices[next++] = i;
            if (stride % 256 || cursor % 512) {
                const u32 n = (c.imageExtent.height + w - 1) / w;
                rows += n;
                saved += n - 1;
            }
        }
        cursor += m.size;
        if (cursor > original) return original;
        padded = align(padded, 512) + align(stride, 256) * m.height;
    }
    if (cursor != original || next != copies.size() || saved < 1 ||
        padded > original + 256 * 1024 || padded > 32u * 1024 * 1024) {
        return original;
    }

    // All checks succeeded. Commit the new layout to the shader and copies together.
    u64 pos = 0;
    for (u32 i = 0; i < src.num_mips; ++i) {
        const auto& m = src.mips[i];
        pos = align(pos, 512);
        const u32 pitch = u32(align(m.pitch * bytes, 256)) / bytes;
        data.extra_base[i] = u32((pos - m.offset) / bytes);
        data.extra_pitch[i] = pitch - m.pitch;
        pos += u64(pitch) * m.height * bytes;
    }
    for (u32 i = 0; i < next; ++i) {
        const u32 level = indices[i];
        copies[i].bufferOffset += u64(data.extra_base[level]) * bytes;
        copies[i].bufferRowLength += data.extra_pitch[level] * w;
    }
    if (Vulkan::RowUpload::Mode() & 2) {
        Vulkan::RowUpload::Note(rows, saved, padded - original);
    }
    return padded;
}

TileManager::TileManager(const Vulkan::Instance& instance_, Vulkan::Scheduler& scheduler_,
                         Vulkan::Runtime& runtime_, StreamBuffer& stream_buffer_)
    : instance{instance_}, scheduler{scheduler_}, runtime{runtime_}, stream_buffer{stream_buffer_} {
    const auto device = instance.GetDevice();
    const std::array<vk::DescriptorSetLayoutBinding, 3> bindings = {{
        {
            .binding = 0,
            .descriptorType = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eCompute,
        },
        {
            .binding = 1,
            .descriptorType = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eCompute,
        },
        {
            .binding = 2,
            .descriptorType = vk::DescriptorType::eUniformBuffer,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eCompute,
        },
    }};

    const vk::DescriptorSetLayoutCreateInfo desc_layout_ci = {
        .flags = vk::DescriptorSetLayoutCreateFlags{},
        .bindingCount = static_cast<u32>(bindings.size()),
        .pBindings = bindings.data(),
    };
    auto desc_layout_result = device.createDescriptorSetLayoutUnique(desc_layout_ci);
    ASSERT_MSG(desc_layout_result.result == vk::Result::eSuccess,
               "Failed to create descriptor set layout: {}",
               vk::to_string(desc_layout_result.result));
    desc_layout = std::move(desc_layout_result.value);

    const vk::DescriptorSetLayout set_layout = *desc_layout;
    const vk::PushConstantRange batch_range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute, .offset = 0, .size = sizeof(u32),
    };
    const vk::PipelineLayoutCreateInfo layout_info = {
        .setLayoutCount = 1U,
        .pSetLayouts = &set_layout,
        .pushConstantRangeCount = 1U,
        .pPushConstantRanges = &batch_range,
    };
    auto [layout_result, layout] = device.createPipelineLayoutUnique(layout_info);
    ASSERT_MSG(layout_result == vk::Result::eSuccess, "Failed to create pipeline layout: {}",
               vk::to_string(layout_result));
    pl_layout = std::move(layout);
}

TileManager::~TileManager() = default;

vk::Pipeline TileManager::GetTilingPipeline(const ImageInfo& info, bool is_tiler) {
    const TilingKey key{
        .tile_mode = info.tile_mode,
        .num_bits = info.num_bits,
        .num_samples = info.num_samples,
        .is_tiler = is_tiler,
    };
    if (const auto it = tiling_pipelines.find(key); it != tiling_pipelines.end()) {
        return *it->second;
    }

    const auto device = instance.GetDevice();
    const auto micro_tile_mode = AmdGpu::GetMicroTileMode(info.tile_mode);
    const bool is_macro = AmdGpu::IsMacroTiled(info.array_mode);
    std::array<u32, 12> spec_data{
        info.num_samples,
        u32(micro_tile_mode),
        AmdGpu::GetMicroTileThickness(info.array_mode),
        u32(is_tiler),
    };
    if (is_macro) {
        const auto macro_tile_mode =
            AmdGpu::CalculateMacrotileMode(info.tile_mode, info.num_bits, info.num_samples);
        spec_data[4] = u32(info.array_mode);
        spec_data[5] = u32(AmdGpu::GetPipeConfig(info.tile_mode));
        spec_data[6] = AmdGpu::GetBankWidth(macro_tile_mode);
        spec_data[7] = AmdGpu::GetBankHeight(macro_tile_mode);
        spec_data[8] = AmdGpu::GetNumBanks(macro_tile_mode);
        spec_data[9] = std::bit_width(spec_data[8]) - 1;
        spec_data[10] = AmdGpu::CalculateTileSplit(info.tile_mode, info.array_mode, micro_tile_mode,
                                                   info.num_bits);
        spec_data[11] = AmdGpu::GetMacrotileAspect(macro_tile_mode);
    }

    std::span<const u32> code;
    switch (info.num_bits) {
    case 8:
        if (instance.IsShaderInt8Supported()) {
            code = is_macro ? std::span<const u32>{TILING_MACRO_8_COMP}
                            : std::span<const u32>{TILING_MICRO_8_COMP};
        } else {
            code = is_macro ? std::span<const u32>{TILING_MACRO_8_PORTABLE_COMP}
                            : std::span<const u32>{TILING_MICRO_8_PORTABLE_COMP};
        }
        break;
    case 16:
        code = is_macro ? std::span<const u32>{TILING_MACRO_16_COMP}
                        : std::span<const u32>{TILING_MICRO_16_COMP};
        break;
    case 32:
        code = is_macro ? std::span<const u32>{TILING_MACRO_32_COMP}
                        : std::span<const u32>{TILING_MICRO_32_COMP};
        break;
    case 64:
        code = is_macro ? std::span<const u32>{TILING_MACRO_64_COMP}
                        : std::span<const u32>{TILING_MICRO_64_COMP};
        break;
    case 96:
        code = is_macro ? std::span<const u32>{TILING_MACRO_96_COMP}
                        : std::span<const u32>{TILING_MICRO_96_COMP};
        break;
    case 128:
        code = is_macro ? std::span<const u32>{TILING_MACRO_128_COMP}
                        : std::span<const u32>{TILING_MICRO_128_COMP};
        break;
    default:
        UNREACHABLE_MSG("Unsupported tiling pixel width {}", info.num_bits);
    }

    if (!is_tiler && HasPaddedKernel(info.num_bits)) {
        switch (info.num_bits) {
        case 32: code = is_macro ? std::span<const u32>{UploadPitch32_1} : std::span<const u32>{UploadPitch32_0}; break;
        case 64: code = is_macro ? std::span<const u32>{UploadPitch64_1} : std::span<const u32>{UploadPitch64_0}; break;
        case 128: code = is_macro ? std::span<const u32>{UploadPitch128_1} : std::span<const u32>{UploadPitch128_0}; break;
        }
    }
    const auto module = Vulkan::CompileSPV(code, device);
    static constexpr auto spec_entries = [] {
        std::array<vk::SpecializationMapEntry, 12> entries{};
        for (u32 i = 0; i < entries.size(); ++i) {
            entries[i] = vk::SpecializationMapEntry{i, i * u32(sizeof(u32)), sizeof(u32)};
        }
        return entries;
    }();

    const u32 spec_count = is_macro ? 12 : 4;
    const vk::SpecializationInfo specialization{
        .mapEntryCount = spec_count,
        .pMapEntries = spec_entries.data(),
        .dataSize = spec_count * sizeof(u32),
        .pData = spec_data.data(),
    };

    const auto module_name = fmt::format("{}_{} {}", magic_enum::enum_name(info.tile_mode),
                                         info.num_bits, is_tiler ? "tiler" : "detiler");
    LOG_INFO(Render_Vulkan, "Creating tiling pipeline {}", module_name);
    Vulkan::SetObjectName(device, module, module_name);

    const vk::PipelineShaderStageCreateInfo shader_ci = {
        .stage = vk::ShaderStageFlagBits::eCompute,
        .module = module,
        .pName = "main",
        .pSpecializationInfo = &specialization,
    };
    const vk::ComputePipelineCreateInfo compute_pipeline_ci = {
        .stage = shader_ci,
        .layout = *pl_layout,
    };

    auto [result, pipeline] =
        device.createComputePipelineUnique(VK_NULL_HANDLE, compute_pipeline_ci);
    ASSERT_MSG(result == vk::Result::eSuccess, "Detiler pipeline creation failed {}",
               vk::to_string(result));
    const auto handle = *pipeline;
    tiling_pipelines.emplace(key, std::move(pipeline));
    device.destroyShaderModule(module);
    return handle;
}

void TileManager::RecordTilingDispatch(vk::Pipeline pipeline, const vk::DescriptorBufferInfo& tiled,
                                       const vk::DescriptorBufferInfo& linear,
                                       const vk::DescriptorBufferInfo& params, u32 dim_x) {
    const u32 max_x = dim_x > 65535u
        ? instance.GetPhysicalDevice().getProperties().limits.maxComputeWorkGroupCount[0] : 65535u;
    scheduler.Record([this, pipeline, layout = *pl_layout, tiled, linear, params,
                      dim_x, max_x](vk::CommandBuffer cmdbuf) {
        cmdbuf.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline);
        const std::array<vk::WriteDescriptorSet, 3> set_writes = {{
            {
                .dstBinding = 0,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eStorageBuffer,
                .pBufferInfo = &tiled,
            },
            {
                .dstBinding = 1,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eStorageBuffer,
                .pBufferInfo = &linear,
            },
            {
                .dstBinding = 2,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eUniformBuffer,
                .pBufferInfo = &params,
            },
        }};
        scheduler.BindHostDescriptors(cmdbuf, vk::PipelineBindPoint::eCompute, layout, *desc_layout, set_writes);
        ASSERT(u64(dim_x) * 64 <= UINT32_MAX);
        u32 group_base = 0;
        do {
            const u32 count = std::min(dim_x - group_base, max_x);
            const u32 texel_base = group_base * 64;
            cmdbuf.pushConstants(layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(texel_base), &texel_base);
            cmdbuf.dispatch(count, 1, 1);
            group_base += count;
            if (group_base < dim_x) {
                const vk::MemoryBarrier2 barrier{
                    .srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
                    .srcAccessMask = vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eShaderWrite,
                    .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
                    .dstAccessMask = vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eShaderWrite,
                };
                cmdbuf.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &barrier});
            }
        } while (group_base < dim_x);
    });
}

std::pair<const Buffer*, u64> TileManager::DetileImage(const VideoCore::Buffer* in_buffer,
                                                       u64 in_offset, const ImageInfo& info) {
    return DetileUpload(in_buffer, in_offset, info, {});
}

std::pair<const Buffer*, u64> TileManager::DetileUpload(const VideoCore::Buffer* in_buffer,
                                                       u64 in_offset, const ImageInfo& info,
                                                       std::span<vk::BufferImageCopy> copies) {
    if (!info.props.is_tiled) {
        return {in_buffer, in_offset};
    }

    LinearUpload data{};
    auto& params = data.original;
    params.bank_swizzle = info.bank_swizzle;
    params.num_slices = info.props.is_volume ? info.size.depth : info.resources.layers;
    params.num_mips = info.resources.levels;
    for (u32 mip = 0; mip < params.num_mips; ++mip) {
        auto& mip_info = params.mips[mip];
        mip_info = info.mips_layout[mip];
        if (info.props.is_block) {
            mip_info.pitch = std::max((mip_info.pitch + 3) / 4, 1U);
            mip_info.height = std::max((mip_info.height + 3) / 4, 1U);
        }
    }

    const bool pitched = HasPaddedKernel(info.num_bits);
    const u64 output_size = pitched ? SetUploadPitch(data, info, copies) : info.guest_size;
    const auto uniform_size = pitched ? sizeof(data) : sizeof(params);
    const vk::DescriptorBufferInfo params_buffer_info{
        .buffer = stream_buffer.Handle(),
        .offset = stream_buffer.Copy(&data, uniform_size, instance.UniformMinAlignment()),
        .range = uniform_size,
    };

    const auto staging = runtime.GetStagingPool().Request(
        output_size, MemoryType::DeviceLocal, pitched ? 512 : 0);

    scheduler.EndRendering();
    runtime.FlushBarriers();

    const vk::DescriptorBufferInfo tiled_buffer_info{
        .buffer = in_buffer->Handle(),
        .offset = in_offset,
        .range = info.guest_size,
    };
    const vk::DescriptorBufferInfo linear_buffer_info{
        .buffer = staging.buffer->Handle(),
        .offset = staging.offset,
        .range = output_size,
    };
    const auto dim_x = static_cast<u32>((info.guest_size / (info.num_bits / 8)) / 64);
    // bbport: recorded with copies of the descriptor infos (threaded recording).
    RecordTilingDispatch(GetTilingPipeline(info, false), tiled_buffer_info, linear_buffer_info,
                         params_buffer_info, dim_x);

    runtime.AccessBuffer(staging.buffer, staging.offset, output_size,
                         vk::PipelineStageFlagBits2::eComputeShader,
                         vk::AccessFlagBits2::eShaderWrite);

    return {staging.buffer, staging.offset};
}

void TileManager::TileImage(Image& in_image, std::span<vk::BufferImageCopy> buffer_copies,
                            const VideoCore::Buffer* out_buffer, u64 out_offset) {
    const auto& info = in_image.info;
    if (!info.props.is_tiled) {
        for (auto& copy : buffer_copies) {
            copy.bufferOffset += out_offset;
        }
        runtime.DownloadImage(&in_image, out_buffer, buffer_copies);
        return;
    }

    TilingInfo params{};
    params.bank_swizzle = info.bank_swizzle;
    params.num_slices = info.props.is_volume ? info.size.depth : info.resources.layers;
    params.num_mips = static_cast<u32>(buffer_copies.size());
    for (u32 mip = 0; mip < params.num_mips; ++mip) {
        auto& mip_info = params.mips[mip];
        mip_info = info.mips_layout[mip];
        if (info.props.is_block) {
            mip_info.pitch = std::max((mip_info.pitch + 3) / 4, 1U);
            mip_info.height = std::max((mip_info.height + 3) / 4, 1U);
        }
    }

    const vk::DescriptorBufferInfo params_buffer_info{
        .buffer = stream_buffer.Handle(),
        .offset = stream_buffer.Copy(&params, sizeof(params), instance.UniformMinAlignment()),
        .range = sizeof(params),
    };

    const auto staging = runtime.GetStagingPool().Request(info.guest_size, MemoryType::DeviceLocal);
    for (auto& copy : buffer_copies) {
        copy.bufferOffset += staging.offset;
    }

    runtime.DownloadImage(&in_image, staging.buffer, buffer_copies);
    runtime.FlushBarriers();

    const vk::DescriptorBufferInfo tiled_buffer_info{
        .buffer = out_buffer->Handle(),
        .offset = out_offset,
        .range = info.guest_size,
    };
    const vk::DescriptorBufferInfo linear_buffer_info{
        .buffer = staging.buffer->Handle(),
        .offset = staging.offset,
        .range = info.guest_size,
    };
    const auto dim_x = static_cast<u32>((info.guest_size / (info.num_bits / 8)) / 64);
    // bbport: recorded with copies of the descriptor infos (threaded recording).
    RecordTilingDispatch(GetTilingPipeline(info, true), tiled_buffer_info, linear_buffer_info,
                         params_buffer_info, dim_x);

    runtime.AccessBuffer(out_buffer, out_offset, info.guest_size,
                         vk::PipelineStageFlagBits2::eComputeShader,
                         vk::AccessFlagBits2::eShaderWrite);
}

} // namespace VideoCore
