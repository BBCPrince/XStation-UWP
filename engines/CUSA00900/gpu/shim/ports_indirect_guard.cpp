// SPDX-License-Identifier: GPL-2.0-or-later
// Ports 2026-12-08 (Bloodborne-Ports-20261208), switch dispatch_check: the check before indirect dispatches,
// from Supermedo bloodborne_pc 1.9.8.7 (7d6d64ef, vk_indirect_guard.{h,cpp}, indirect_dispatch_guard.comp).
// The game's shaders write the group counts of the next dispatch into its memory, and sometimes they hold
// nonsense (1.2 and 3.8 billion groups seen on PC), which keeps the GPU busy until the device is lost. A
// one-thread compute pass copies the counts into a slot of our own that the dispatch then reads: counts within
// the limits as they are, all others as zero groups (that dispatch is skipped and logged).
// Changes from theirs: one file, no Rasterizer member (the class layout stays), stderr log, limit 1<<20 groups
// in all. The Xbox driver has no push descriptors (first Xbox run 0.1.4.126: "unavailable"), so the counts are
// first copied into a source buffer of our own and the check reads it through one descriptor set written once.
#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include "bb_port_fixes.h"
#include "indirect_dispatch_guard_comp.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

#include <vk_mem_alloc.h>

namespace Vulkan::PortsIndirectGuard {
namespace {

constexpr u32 NumSlots = 1024;
constexpr u32 SlotBytes = 16;
constexpr u32 ReportCapacity = 256;
constexpr u64 ReportBytes = 16 + u64{ReportCapacity} * 16;
constexpr u32 DefaultTotal = 1u << 20;

struct Push {
    u32 limits[4];
    u32 source;
    u32 slot;
    u32 ticket;
    u32 capacity;
};
static_assert(sizeof(Push) == 32);

struct Ticket {
    u32 ticket;
    u64 hash;
    u64 address;
};

class Checker {
public:
    explicit Checker(const Instance& instance) {
        const auto properties = instance.GetPhysicalDevice().getProperties();
        const auto& device_max = properties.limits.maxComputeWorkGroupCount;
        limits = {device_max[0], device_max[1], device_max[2], DefaultTotal};
        allocator = instance.GetAllocator();
        const VkBufferCreateInfo slot_ci{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = u64{NumSlots} * SlotBytes,
            .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT};
        const VmaAllocationCreateInfo slot_alloc{.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        const VkBufferCreateInfo source_ci{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = u64{NumSlots} * SlotBytes,
            .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
        const VkBufferCreateInfo report_ci{.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                                           .size = ReportBytes,
                                           .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT};
        const VmaAllocationCreateInfo report_alloc{
            .flags = VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT,
            .usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
            .requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT};
        VmaAllocationInfo report_info{};
        if (vmaCreateBuffer(allocator, &slot_ci, &slot_alloc, &slot_buffer, &slot_allocation, nullptr) !=
                VK_SUCCESS ||
            vmaCreateBuffer(allocator, &source_ci, &slot_alloc, &source_buffer, &source_allocation, nullptr) !=
                VK_SUCCESS ||
            vmaCreateBuffer(allocator, &report_ci, &report_alloc, &report_buffer, &report_allocation,
                            &report_info) != VK_SUCCESS ||
            !report_info.pMappedData || !CreateObjects(instance.GetDevice())) {
            std::fprintf(stderr, "Port fix dispatch_check: unavailable (buffers or pipeline not made)\n");
            return;
        }
        std::memset(report_info.pMappedData, 0, ReportBytes);
        reports = static_cast<volatile u32*>(report_info.pMappedData);
        enabled = true;
        std::fprintf(stderr, "Port fix dispatch_check: on, at most %u groups (%u x %u x %u per dimension)\n",
                     limits[3], limits[0], limits[1], limits[2]);
    }

    bool Enabled() const {
        return enabled;
    }

    bool CreateObjects(vk::Device device) {
        std::array<vk::DescriptorSetLayoutBinding, 3> bindings{};
        for (u32 i = 0; i < 3; ++i) {
            bindings[i] = {.binding = i,
                           .descriptorType = vk::DescriptorType::eStorageBuffer,
                           .descriptorCount = 1,
                           .stageFlags = vk::ShaderStageFlagBits::eCompute};
        }
        auto set_layout = device.createDescriptorSetLayoutUnique(
            {.bindingCount = static_cast<u32>(bindings.size()),
             .pBindings = bindings.data()});
        if (set_layout.result != vk::Result::eSuccess) {
            return false;
        }
        const vk::PushConstantRange range{
            .stageFlags = vk::ShaderStageFlagBits::eCompute, .offset = 0, .size = sizeof(Push)};
        auto layout_r = device.createPipelineLayoutUnique({.setLayoutCount = 1,
                                                           .pSetLayouts = &*set_layout.value,
                                                           .pushConstantRangeCount = 1,
                                                           .pPushConstantRanges = &range});
        if (layout_r.result != vk::Result::eSuccess) {
            return false;
        }
        auto module = device.createShaderModuleUnique(
            {.codeSize = sizeof(INDIRECT_DISPATCH_GUARD_COMP), .pCode = INDIRECT_DISPATCH_GUARD_COMP});
        if (module.result != vk::Result::eSuccess) {
            return false;
        }
        auto pipeline_r = device.createComputePipelineUnique(
            {}, {.stage = {.stage = vk::ShaderStageFlagBits::eCompute, .module = *module.value, .pName = "main"},
                 .layout = *layout_r.value});
        if (pipeline_r.result != vk::Result::eSuccess) {
            return false;
        }
        const vk::DescriptorPoolSize pool_size{.type = vk::DescriptorType::eStorageBuffer, .descriptorCount = 3};
        auto pool_r = device.createDescriptorPoolUnique({.maxSets = 1, .poolSizeCount = 1, .pPoolSizes = &pool_size});
        if (pool_r.result != vk::Result::eSuccess) {
            return false;
        }
        const vk::DescriptorSetLayout set_layout_handle = *set_layout.value;
        auto sets = device.allocateDescriptorSets(
            {.descriptorPool = *pool_r.value, .descriptorSetCount = 1, .pSetLayouts = &set_layout_handle});
        if (sets.result != vk::Result::eSuccess || sets.value.size() != 1) {
            return false;
        }
        // The set never changes after this, so every command buffer may use it.
        const std::array<vk::DescriptorBufferInfo, 3> buffers{
            vk::DescriptorBufferInfo{source_buffer, 0, u64{NumSlots} * SlotBytes},
            vk::DescriptorBufferInfo{slot_buffer, 0, u64{NumSlots} * SlotBytes},
            vk::DescriptorBufferInfo{report_buffer, 0, ReportBytes}};
        std::array<vk::WriteDescriptorSet, 3> writes{};
        for (u32 i = 0; i < 3; ++i) {
            writes[i] = {.dstSet = sets.value[0],
                         .dstBinding = i,
                         .descriptorCount = 1,
                         .descriptorType = vk::DescriptorType::eStorageBuffer,
                         .pBufferInfo = &buffers[i]};
        }
        device.updateDescriptorSets(writes, {});
        set = sets.value[0];
        pool = std::move(pool_r.value);
        set_layout_obj = std::move(set_layout.value);
        layout = std::move(layout_r.value);
        pipeline = std::move(pipeline_r.value);
        return true;
    }

    // Records the check; returns where the dispatch reads its counts.
    void Prepare(Scheduler& scheduler, vk::Buffer& args, u64& offset, u64 hash, u64 address) {
        Poll();
        const u32 slot = next_slot;
        next_slot = (next_slot + 1) % NumSlots;
        u32 ticket = ++next_ticket;
        if (ticket == 0) {
            ticket = ++next_ticket;
        }
        tickets[ticket % tickets.size()] = {ticket, hash, address};
        const u32 slot_dword = slot * (SlotBytes / static_cast<u32>(sizeof(u32)));
        const Push push{.limits = {limits[0], limits[1], limits[2], limits[3]},
                        .source = slot_dword,
                        .slot = slot_dword,
                        .ticket = ticket,
                        .capacity = ReportCapacity};
        const vk::Pipeline handle = *pipeline;
        const vk::PipelineLayout pipeline_layout = *layout;
        const vk::DescriptorSet set_handle = set;
        const vk::Buffer source = source_buffer;
        const vk::Buffer from = args;
        const vk::BufferCopy copy{.srcOffset = offset, .dstOffset = u64{slot} * SlotBytes, .size = 3 * sizeof(u32)};
        scheduler.Record([handle, pipeline_layout, set_handle, source, from, copy, push](vk::CommandBuffer cmdbuf) {
            // The counts were written by an earlier shader or copy of the game.
            const vk::MemoryBarrier2 before{.srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
                                            .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
                                            .dstStageMask = vk::PipelineStageFlagBits2::eCopy,
                                            .dstAccessMask = vk::AccessFlagBits2::eTransferRead |
                                                             vk::AccessFlagBits2::eTransferWrite};
            cmdbuf.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &before});
            cmdbuf.copyBuffer(from, source, copy);
            const vk::MemoryBarrier2 copied{.srcStageMask = vk::PipelineStageFlagBits2::eCopy,
                                            .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                                            .dstStageMask = vk::PipelineStageFlagBits2::eComputeShader,
                                            .dstAccessMask = vk::AccessFlagBits2::eShaderRead};
            cmdbuf.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &copied});
            cmdbuf.bindPipeline(vk::PipelineBindPoint::eCompute, handle);
            cmdbuf.bindDescriptorSets(vk::PipelineBindPoint::eCompute, pipeline_layout, 0, set_handle, {});
            cmdbuf.pushConstants(pipeline_layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(Push), &push);
            cmdbuf.dispatch(1, 1, 1);
            const vk::MemoryBarrier2 barrier{.srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
                                             .srcAccessMask = vk::AccessFlagBits2::eShaderWrite,
                                             // XStation 0.1.4.549: the driver reads the counts with a copy of its own before the
                                             // dispatch. Without "copy" here the dispatch sometimes ran with what was in the slot
                                             // before: billions of groups, the freeze at the first world load on the PC.
                                             .dstStageMask = vk::PipelineStageFlagBits2::eDrawIndirect | vk::PipelineStageFlagBits2::eCopy,
                                             .dstAccessMask = vk::AccessFlagBits2::eIndirectCommandRead | vk::AccessFlagBits2::eTransferRead};
            cmdbuf.pipelineBarrier2({.memoryBarrierCount = 1, .pMemoryBarriers = &barrier});
        });
        args = slot_buffer;
        offset = u64{slot} * SlotBytes;
    }

    void Poll() {
        const u32 count = reports[0];
        if (count == logged) {
            return;
        }
        if (count - logged > ReportCapacity) {
            skipped += count - logged - ReportCapacity;
            logged = count - ReportCapacity;
        }
        while (logged != count) {
            volatile u32* entry = reports + 4 + (logged % ReportCapacity) * 4;
            const u32 ticket = entry[0];
            if (ticket == 0) {
                break;
            }
            const u32 x = entry[1], y = entry[2], z = entry[3];
            entry[0] = 0;
            ++logged;
            ++skipped;
            if (!(skipped <= 8 || std::has_single_bit(skipped))) {
                continue;
            }
            const Ticket& known = tickets[ticket % tickets.size()];
            std::fprintf(stderr,
                         "Port fix dispatch_check: skipped shader %08llx, %u x %u x %u groups read at %#llx "
                         "(number %llu of this run)\n",
                         static_cast<unsigned long long>(known.ticket == ticket ? known.hash : 0), x, y, z,
                         static_cast<unsigned long long>(known.ticket == ticket ? known.address : 0),
                         static_cast<unsigned long long>(skipped));
            std::fflush(stderr);
        }
    }

private:
    bool enabled = false;
    std::array<u32, 4> limits{};
    VmaAllocator allocator{};
    VkBuffer slot_buffer{};
    VmaAllocation slot_allocation{};
    VkBuffer source_buffer{};
    VmaAllocation source_allocation{};
    VkBuffer report_buffer{};
    VmaAllocation report_allocation{};
    volatile u32* reports = nullptr;
    vk::UniqueDescriptorSetLayout set_layout_obj;
    vk::UniqueDescriptorPool pool;
    vk::DescriptorSet set{};
    vk::UniquePipelineLayout layout;
    vk::UniquePipeline pipeline;
    u32 next_slot = 0;
    u32 next_ticket = 0;
    u32 logged = 0;
    u64 skipped = 0;
    std::array<Ticket, 4096> tickets{};
};

Checker* g_checker = nullptr; // made on the first indirect dispatch, kept for the process
std::once_flag g_once;

} // namespace

// Called by Rasterizer::DispatchIndirectRecord (one recording thread) before the dispatch's own bindings.
void Check(const Instance& instance, Scheduler& scheduler, vk::Buffer& args, u64& offset, u32 size, u64 hash,
           u64 address) {
    if (!BbPortFixes::On(BbPortFixes::DispatchCheckBit) || size < 3 * sizeof(u32) || (offset & 3) != 0) {
        return;
    }
    std::call_once(g_once, [&] { g_checker = new Checker(instance); });
    if (g_checker->Enabled()) {
        g_checker->Prepare(scheduler, args, offset, hash, address);
    }
}

} // namespace Vulkan::PortsIndirectGuard
