#include "ready401.h"
// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "bbport_memory_ledger.h"
#include <numeric>
#include <fmt/format.h>

#include "common/alignment.h"
#include "common/assert.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

#include <vk_mem_alloc.h>
#include <cstdio>
extern "C" void runtime_memory_report_committed(void);
#ifdef _WIN32
#include <windows.h>
#endif

namespace VideoCore {
static thread_local bool optionalMesh477=false;
std::unique_ptr<Buffer> TryMesh477(const Vulkan::Instance& instance) {
    struct Reset {~Reset(){optionalMesh477=false;}} reset;
    optionalMesh477=true;
    auto b=std::make_unique<Buffer>(instance,0,XsReady401::Bytes,MemoryType::Stream,XsReady401::Label);
    if(!b->Handle() || b->mapped_data.size()!=XsReady401::Bytes || !b->is_coherent)return {};
    return b;
}
bool XsShareArenaMemory();
namespace {
thread_local const vk::BufferCreateInfo* share_placement = nullptr;
struct ArenaPlacement {
    const vk::BufferCreateInfo* saved;
    explicit ArenaPlacement(const vk::BufferCreateInfo* key) : saved(share_placement) {
        share_placement=key;
    }
    ~ArenaPlacement(){share_placement=saved;}
};
}


std::string_view BufferTypeName(MemoryType type) {
    switch (type) {
    case MemoryType::HostUncached:
        return "HostUncached";
    case MemoryType::HostCached:
        return "HostCached";
    case MemoryType::Stream:
        return "Stream";
    case MemoryType::DeviceLocal:
        return "DeviceLocal";
    case MemoryType::Sparse:
        return "Sparse";
    default:
        return "Invalid";
    }
}

[[nodiscard]] VkMemoryPropertyFlags MemoryUsagePreferredVmaFlags(MemoryType type) {
    return type != MemoryType::DeviceLocal ? VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                           : VkMemoryPropertyFlagBits{};
}

[[nodiscard]] VmaAllocationCreateFlags MemoryUsageVmaFlags(MemoryType type) {
    switch (type) {
    case MemoryType::HostUncached:
    case MemoryType::Stream:
        return VMA_ALLOCATION_CREATE_MAPPED_BIT |
               VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
    case MemoryType::HostCached:
        return VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
    case MemoryType::DeviceLocal:
    default:
        return {};
    }
}

[[nodiscard]] VmaMemoryUsage MemoryUsageVma(MemoryType type) {
    switch (type) {
    case MemoryType::DeviceLocal:
    case MemoryType::Stream:
        return VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    case MemoryType::HostUncached:
    case MemoryType::HostCached:
        return VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
    default:
        return VMA_MEMORY_USAGE_UNKNOWN;
    }
}

UniqueBuffer::UniqueBuffer(vk::Device device_, VmaAllocator allocator_)
    : device{device_}, allocator{allocator_} {}

UniqueBuffer::~UniqueBuffer() {
    Destroy();
}

void UniqueBuffer::Destroy() {
    if (allocation) {
        BbMemoryLedger::Resource("destroy","buffer",allocator,allocation);
        if(const char* trace=std::getenv("BB_MEMORY_ALLOCATION_TRACE");trace && trace[0]=='1') {
            VmaAllocationInfo info{};vmaGetAllocationInfo(allocator,allocation,&info);
            if(info.size>=8_MB)std::printf("GPU allocation release: %llu KiB %s\n",(unsigned long long)(info.size>>10),info.pName ? info.pName : "unnamed");
        }
        vmaDestroyBuffer(allocator, buffer, allocation);
    } else if (buffer) {
        device.destroyBuffer(buffer);
    }
    buffer = VK_NULL_HANDLE;
    allocation = VK_NULL_HANDLE;
    bda_addr = 0;
}

void UniqueBuffer::Create(vk::BufferCreateInfo& buffer_ci, MemoryType mem_type,
                          VmaAllocationInfo* out_alloc_info) {
    const bool with_bda = bool(buffer_ci.usage & vk::BufferUsageFlagBits::eShaderDeviceAddress);
    if (mem_type != MemoryType::Sparse) {
        const VmaAllocationCreateFlags bda_flag =
            // VMA uses VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT on shared blocks
            // (allocator creation flag set in vk_instance.cpp). A mandatory
            // dedicated allocation from the driver still takes precedence.
            ((with_bda && share_placement!=&buffer_ci) ||
             (mem_type==MemoryType::Stream && buffer_ci.size==XsReady401::Bytes &&
              buffer_ci.usage==(vk::BufferUsageFlagBits::eVertexBuffer |
                               vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eTransferSrc)))
                 ? VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT : 0;
        const VmaAllocationCreateInfo alloc_ci = {
            .flags =
                VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT | bda_flag | MemoryUsageVmaFlags(mem_type),
            .usage = MemoryUsageVma(mem_type),
            .requiredFlags = 0,
            .preferredFlags = MemoryUsagePreferredVmaFlags(mem_type),
            .pool = VK_NULL_HANDLE,
            .pUserData = nullptr,
        };

        const VkBufferCreateInfo buffer_ci_unsafe = static_cast<VkBufferCreateInfo>(buffer_ci);
        VkBuffer unsafe_buffer{};
        VkResult result = vmaCreateBuffer(allocator, &buffer_ci_unsafe, &alloc_ci, &unsafe_buffer,
                                          &allocation, out_alloc_info);
        // Speculative storage must never force an over-budget retry or
        // enter the fatal demand-allocation path.
        if (optionalMesh477 && result!=VK_SUCCESS) {
            allocation={};buffer=nullptr;
            return;
        }
        if (result == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
            // bbport: VRAM full: past the budget, in system memory if need be (see image.cpp).
            Vulkan::NoteOverBudget("buffer");
            VmaAllocationCreateInfo over_budget = alloc_ci;
            over_budget.flags &= ~VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT;
            result = vmaCreateBuffer(allocator, &buffer_ci_unsafe, &over_budget, &unsafe_buffer,
                                     &allocation, out_alloc_info);
        }
        if (result != VK_SUCCESS) {
            runtime_memory_report_committed();
            VmaTotalStatistics stats{}; vmaCalculateStatistics(allocator,&stats);
            std::fprintf(stderr,"Allocation failure: VMA %u blocks, %u allocations; %llu MiB allocated, %llu MiB reserved, %llu MiB unused\n",
                stats.total.statistics.blockCount,stats.total.statistics.allocationCount,
                (unsigned long long)(stats.total.statistics.allocationBytes>>20),
                (unsigned long long)(stats.total.statistics.blockBytes>>20),
                (unsigned long long)((stats.total.statistics.blockBytes-stats.total.statistics.allocationBytes)>>20));
            VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{}; vmaGetHeapBudgets(allocator,budgets);
            for(unsigned i=0;i<VK_MAX_MEMORY_HEAPS;++i) if(budgets[i].statistics.blockCount)
                std::fprintf(stderr,"Allocation heap %u: usage %llu MiB, budget %llu MiB, blocks %llu MiB\n",i,
                    (unsigned long long)(budgets[i].usage>>20),(unsigned long long)(budgets[i].budget>>20),
                    (unsigned long long)(budgets[i].statistics.blockBytes>>20));
#ifdef _WIN32
            APP_MEMORY_INFORMATION app{};
            if(GetProcessInformation(GetCurrentProcess(),ProcessAppMemoryInfo,&app,sizeof(app)))
                std::fprintf(stderr,"Allocation app: total %llu MiB, available %llu MiB, private %llu MiB\n",
                    (unsigned long long)(app.TotalCommitUsage>>20),(unsigned long long)(app.AvailableCommit>>20),
                    (unsigned long long)(app.PrivateCommitUsage>>20));
#endif
        }
        ASSERT_MSG(result == VK_SUCCESS,
                   "Failed allocating buffer: size={}, type={}, usage={:#x}, error={}",
                   buffer_ci.size, BufferTypeName(mem_type), u32(buffer_ci.usage),
                   vk::to_string(vk::Result{result}));
        buffer = vk::Buffer{unsafe_buffer};
        BbMemoryLedger::Resource("create","buffer",allocator,allocation,buffer_ci.size,u32(buffer_ci.usage));
    } else {
        buffer_ci.flags |=
            vk::BufferCreateFlagBits::eSparseBinding | vk::BufferCreateFlagBits::eSparseResidency;
        buffer = Vulkan::Check(device.createBuffer(buffer_ci));
    }

    if (with_bda) {
        const vk::BufferDeviceAddressInfo bda_info = {
            .buffer = buffer,
        };
        auto bda_result = device.getBufferAddress(bda_info);
        ASSERT_MSG(bda_result != 0, "Failed to get buffer device address");
        bda_addr = bda_result;
    }
}

Buffer::Buffer(const Vulkan::Instance& instance, VAddr cpu_addr_, u64 size_bytes_,
               MemoryType mem_type_, std::string_view debug_name)
    : cpu_addr{cpu_addr_}, size_bytes{size_bytes_}, mem_type{mem_type_},
      buffer{instance.GetDevice(), instance.GetAllocator()} {

    // The immutable mesh store supplies only IA inputs. Dozen translates
    // storage or device-address usage into a D3D12 UAV and, when bindless,
    // shader descriptor slots. No shader or GPU writer sees these buffers.
    // Check the unique call-site token, not a matching text or allocation size.
    const bool mesh401=debug_name.data()==XsReady401::Label && cpu_addr==0 &&
        mem_type==MemoryType::Stream && size_bytes==XsReady401::Bytes;
    const auto read401=vk::BufferUsageFlagBits::eVertexBuffer |
                       vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eTransferSrc;
    vk::BufferCreateInfo buffer_ci = {
        .size = size_bytes,
        .usage = mesh401 ? read401 : AllFlags,
        .sharingMode = vk::SharingMode::eExclusive,
    };
    VmaAllocationInfo alloc_info{};
    const auto allocation_name = fmt::format("Buffer {} {:#x}:{:#x} {}",
                                             BufferTypeName(mem_type), cpu_addr, size_bytes,
                                             debug_name);
    const BbMemoryLedger::Scope ledger_owner{allocation_name};
    const bool placement = cpu_addr && size_bytes && size_bytes<=2_MB &&
        (mem_type==MemoryType::DeviceLocal || mem_type==MemoryType::HostCached) &&
        (instance.IsIntegrated() || std::getenv("BB_GPU_USER_DIR")) && XsShareArenaMemory();
    {
        ArenaPlacement scope{placement ? &buffer_ci : nullptr};
        buffer.Create(buffer_ci, mem_type, &alloc_info);
    }
    if(optionalMesh477 && !buffer.allocation)return;
    if(placement && buffer.allocation){
        static std::atomic<unsigned> shared_count{0},solo_count{0};
        VmaAllocationInfo2 a{};
        vmaGetAllocationInfo2(instance.GetAllocator(),buffer.allocation,&a);
        auto& count=a.dedicatedMemory ? solo_count : shared_count;
        if((count.fetch_add(1,std::memory_order_relaxed)&255)==0){
            std::printf("XsPlace grouped=%u dedicated=%u heapKiB=%llu offsetKiB=%llu sizeKiB=%llu kind=%u\n",
                shared_count.load(),solo_count.load(),(unsigned long long)(a.blockSize>>10),
                (unsigned long long)(alloc_info.offset>>10),(unsigned long long)(alloc_info.size>>10),
                unsigned(mem_type));
        }
    }
    if (buffer.allocation) {
        vmaSetAllocationName(instance.GetAllocator(), buffer.allocation, allocation_name.c_str());
        if(mesh401){
            static std::atomic<bool> reported{false};
            if(!reported.exchange(true,std::memory_order_relaxed)){
                VmaAllocationInfo2 info{};
                vmaGetAllocationInfo2(instance.GetAllocator(),buffer.allocation,&info);
                std::printf("XsMeshInput usage=%u dedicated=%u mapped=%d\n",unsigned(buffer_ci.usage),
                            unsigned(info.dedicatedMemory),int(alloc_info.pMappedData!=nullptr));
            }
        }
        if(const char* trace=std::getenv("BB_MEMORY_ALLOCATION_TRACE");trace && trace[0]=='1' && size_bytes>=8_MB) {
            VmaTotalStatistics stats{};vmaCalculateStatistics(instance.GetAllocator(),&stats);
            std::printf("GPU allocation create: %llu KiB %s; VMA total %llu KiB\n",(unsigned long long)(size_bytes>>10),allocation_name.c_str(),(unsigned long long)(stats.total.statistics.allocationBytes>>10));
        }
    }

    const auto device = instance.GetDevice();
    if (!debug_name.empty()) {
        Vulkan::SetObjectName(device, Handle(), debug_name);
    } else {
        Vulkan::SetObjectName(device, Handle(), "Buffer {:#x}:{:#x}", cpu_addr, size_bytes);
    }

    if (mem_type != MemoryType::Sparse) {
        VkMemoryPropertyFlags property_flags{};
        vmaGetAllocationMemoryProperties(instance.GetAllocator(), buffer.allocation,
                                         &property_flags);
        if (alloc_info.pMappedData) {
            mapped_data = std::span<u8>{std::bit_cast<u8*>(alloc_info.pMappedData), size_bytes};
        }
        is_coherent = property_flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    }
}

void Buffer::Flush(u64 offset, u64 size) {
    if (mapped_data.empty() || is_coherent) {
        return;
    }
    vmaFlushAllocation(buffer.allocator, buffer.allocation, offset, size);
}

void Buffer::Invalidate(u64 offset, u64 size) {
    if (mapped_data.empty() || is_coherent) {
        return;
    }
    vmaInvalidateAllocation(buffer.allocator, buffer.allocation, offset, size);
}

constexpr u64 WATCHES_INITIAL_RESERVE = 0x100;
constexpr u64 WATCHES_RESERVE_CHUNK = 0x100;

StreamBuffer::StreamBuffer(const Vulkan::Instance& instance, Vulkan::Scheduler& scheduler_,
                           MemoryType mem_type, u64 size_bytes, std::string_view debug_name)
    : Buffer{instance, 0, size_bytes, mem_type, debug_name}, scheduler{scheduler_},
      non_coherent_atom_size{instance.NonCoherentAtomSize()} {
    ReserveWatches(current_watches, WATCHES_INITIAL_RESERVE);
    ReserveWatches(previous_watches, WATCHES_INITIAL_RESERVE);
    Vulkan::SetObjectName(instance.GetDevice(), Handle(), "StreamBuffer({}):{:#x}",
                          BufferTypeName(mem_type), size_bytes);
}

bool StreamBuffer::PrepareMap(u64 size, u64 alignment, bool allow_wait) {
    if (!mapped_data.empty() && !is_coherent) {
        size = Common::AlignUp(size, non_coherent_atom_size);
        alignment =
            alignment > 0 ? std::lcm(alignment, non_coherent_atom_size) : non_coherent_atom_size;
    }

    if (size > this->size_bytes) {
        return false;
    }

    if (alignment > 0) {
        offset = Common::AlignUp(offset, alignment);
    }

    if (offset + size > this->size_bytes) {
        // The buffer would overflow, save the amount of used watches and reset the state.
        invalidation_mark = current_watch_cursor;
        current_watch_cursor = 0;
        offset = 0;

        // Swap watches and reset waiting cursors.
        std::swap(previous_watches, current_watches);
        wait_cursor = 0;
        wait_bound = 0;
    }

    if (!WaitPendingOperations(offset + size, allow_wait)) {
        return false;
    }

    mapped_size = size;
    return true;
}

std::pair<u8*, u64> StreamBuffer::Map(u64 size, u64 alignment, bool allow_wait) {
    if (!PrepareMap(size, alignment, allow_wait)) {
        return {nullptr, 0};
    }
    u8* const data = mapped_data.empty() ? nullptr : mapped_data.data() + offset;
    return {data, offset};
}

void StreamBuffer::Commit() {
    if (mem_type == MemoryType::HostCached) {
        Invalidate(offset, mapped_size);
    } else {
        Flush(offset, mapped_size);
    }
    AdvanceAndWatch();
}

std::optional<u64> StreamBuffer::Reserve(u64 size, u64 alignment, bool allow_wait) {
    if (!PrepareMap(size, alignment, allow_wait)) {
        return std::nullopt;
    }
    const u64 reserved_offset = offset;
    AdvanceAndWatch();
    return reserved_offset;
}

void StreamBuffer::AdvanceAndWatch() {
    offset += mapped_size;
    const u64 tick = scheduler.CurrentTick();
    last_tick = tick;

    // Extend the last watch if it belongs to the same tick.
    if (current_watch_cursor != 0 && current_watches[current_watch_cursor - 1].tick == tick) {
        current_watches[current_watch_cursor - 1].upper_bound = offset;
        return;
    }

    if (current_watch_cursor + 1 >= current_watches.size()) {
        // Ensure that there are enough watches.
        ReserveWatches(current_watches, WATCHES_RESERVE_CHUNK);
    }

    auto& watch = current_watches[current_watch_cursor++];
    watch.upper_bound = offset;
    watch.tick = tick;
}

void StreamBuffer::ReserveWatches(std::vector<Watch>& watches, std::size_t grow_size) {
    watches.resize(watches.size() + grow_size);
}

bool StreamBuffer::WaitPendingOperations(u64 requested_upper_bound, bool allow_wait) {
    if (!invalidation_mark) {
        return true;
    }
    while (requested_upper_bound > wait_bound && wait_cursor < *invalidation_mark) {
        auto& watch = previous_watches[wait_cursor];
        if (!scheduler.IsFree(watch.tick) && !allow_wait) {
            return false;
        }
        scheduler.Wait(watch.tick);
        wait_bound = watch.upper_bound;
        ++wait_cursor;
    }
    return true;
}

} // namespace VideoCore
