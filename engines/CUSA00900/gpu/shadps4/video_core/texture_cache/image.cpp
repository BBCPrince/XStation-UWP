#include "shared506.h"
#include "first480.h"
#include "ahead483.h"
#include <bitset>
#include "learn482.h"
// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "bbport_toggles.h"
#include "bbport_memory_ledger.h"
#include <ranges>
#include <chrono>
#include "bbport_process_memory.h"
#include <vulkan/vulkan_format_traits.hpp>
#include "xs_transfer.h"
#include "zero_split.h"
#include "pressure473.h"
#include "stream475.h"
#include <vector>
#include <utility>
#include <mutex>
#include <memory>
#include <map>
#include <set>
#include <atomic>
#include <cstdlib>
#include <fmt/format.h>
#include "common/assert.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/blit_helper.h"
#include "video_core/texture_cache/image.h"

#include <vk_mem_alloc.h>

namespace VideoCore {

using namespace Vulkan;

Common::IncrementalIdProvider<u64> Image::global_image_uid{};

static vk::ImageUsageFlags ImageUsageFlags(const Vulkan::Instance& instance,
                                           const ImageInfo& info) {
    vk::ImageUsageFlags usage = vk::ImageUsageFlagBits::eTransferSrc |
                                vk::ImageUsageFlagBits::eTransferDst |
                                vk::ImageUsageFlagBits::eSampled;
    if (!info.props.is_block) {
        if (info.props.is_depth) {
            usage |= vk::ImageUsageFlagBits::eDepthStencilAttachment;
        } else {
            usage |= vk::ImageUsageFlagBits::eColorAttachment;
            if (instance.IsAttachmentFeedbackLoopLayoutSupported()) {
                usage |= vk::ImageUsageFlagBits::eAttachmentFeedbackLoopEXT;
            }
            // Always create images with storage flag to avoid needing re-creation in case of e.g
            // compute clears This sacrifices a bit of performance but is less work. ExtendedUsage
            // flag is also used.
            usage |= vk::ImageUsageFlagBits::eStorage;
        }
    } else if (instance.IsBlockTexelViewSupported()) {
        // Storage usage on a compressed image is for an uncompressed block
        // view. Extended usage cannot supply a view type the device does not
        // support; uploads and detiling already use transfer buffers otherwise.
        usage |= vk::ImageUsageFlagBits::eStorage;
    }

    return usage;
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
        UNREACHABLE();
    }
}

static vk::FormatFeatureFlags2 FormatFeatureFlags(const vk::ImageUsageFlags usage_flags) {
    vk::FormatFeatureFlags2 feature_flags{};
    if (usage_flags & vk::ImageUsageFlagBits::eTransferSrc) {
        feature_flags |= vk::FormatFeatureFlagBits2::eTransferSrc;
    }
    if (usage_flags & vk::ImageUsageFlagBits::eTransferDst) {
        feature_flags |= vk::FormatFeatureFlagBits2::eTransferDst;
    }
    if (usage_flags & vk::ImageUsageFlagBits::eSampled) {
        feature_flags |= vk::FormatFeatureFlagBits2::eSampledImage;
    }
    if (usage_flags & vk::ImageUsageFlagBits::eColorAttachment) {
        feature_flags |= vk::FormatFeatureFlagBits2::eColorAttachment;
    }
    if (usage_flags & vk::ImageUsageFlagBits::eDepthStencilAttachment) {
        feature_flags |= vk::FormatFeatureFlagBits2::eDepthStencilAttachment;
    }
    // Note: StorageImage is intentionally ignored for now since it is always set, and can mess up
    // compatibility checks.
    return feature_flags;
}

UniqueImage::~UniqueImage() {
    Destroy();
}

void UniqueImage::Destroy() {
    if (image) {
        BbMemoryLedger::Resource("destroy","image",allocator,allocation);
        vmaDestroyImage(allocator, image, allocation);
        image = vk::Image{};
        allocation = {};
    }
}

extern "C" uint64_t runtime_memory_make_room(uint64_t bytes); // runtime_memory.c (pager)

// XStation 2026-11-21: images share VMA's memory blocks (BB_IMAGE_SUBALLOC=0: one heap each, the old way). A spot in a
// shared block keeps an old image's contents where a new heap was zeros, so Image's constructor clears it once.
// XStation 2026-11-21 (eighth version): only block-compressed images share blocks (set by Image's constructor around
// Create). Drawable ones in shared blocks showed wrong glows even zeroed (0.1.4.17): they keep their own heap.
thread_local bool bb_image_shareable = false;
static bool BbImageSuballoc() {
    static const bool on = [] {
        const char* env = std::getenv("BB_IMAGE_SUBALLOC");
        return !env || env[0] != '0'; // eleventh version: on again (the user: the glows are an old bug, not this)
    }();
    return on;
}

// XStation 2026-11-21: the memory figures when an image's memory can't be had (first 8 times): VMA's memory objects
// (each one D3D12 heap) and per heap VMA's and the driver's usage and budget.
static void BbLogImageAllocation(VmaAllocator allocator, const char* what, VkResult result) {
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) >= 8) {
        return;
    }
    VmaTotalStatistics stats{};
    vmaCalculateStatistics(allocator, &stats);
    VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{};
    vmaGetHeapBudgets(allocator, budgets);
    VmaAllocatorInfo info{};
    vmaGetAllocatorInfo(allocator, &info);
    vk::PhysicalDeviceMemoryBudgetPropertiesEXT driver{};
    vk::PhysicalDeviceMemoryProperties2 props{};
    props.pNext = &driver;
    vk::PhysicalDevice{info.physicalDevice}.getMemoryProperties2(&props);
    const auto mib = [](u64 v) { return (unsigned long long)(v >> 20); };
    std::printf("GPU image memory: %s (%s); VMA %u memory objects %llu MiB, %u allocations %llu MiB, largest free range %llu KiB\n",
                what, vk::to_string(vk::Result{result}).c_str(), stats.total.statistics.blockCount,
                mib(stats.total.statistics.blockBytes), stats.total.statistics.allocationCount,
                mib(stats.total.statistics.allocationBytes), (unsigned long long)(stats.total.unusedRangeSizeMax >> 10));
    for (u32 h = 0; h < props.memoryProperties.memoryHeapCount; ++h) {
        std::printf("  heap %u: %llu MiB; VMA %u objects %llu MiB, usage %llu of budget %llu MiB; driver usage %llu of budget %llu MiB\n",
                    h, mib(props.memoryProperties.memoryHeaps[h].size), budgets[h].statistics.blockCount,
                    mib(budgets[h].statistics.blockBytes), mib(budgets[h].usage), mib(budgets[h].budget),
                    mib(driver.heapUsage[h]), mib(driver.heapBudget[h]));
    }
    std::fflush(stdout);
}

// Spare images have never held game content. Their initialization commands
// were recorded earlier on the same ordered graphics queue as the first use.
namespace {
thread_local bool xs_speculative=false;
struct XsShape {
    Learn482::Pattern learn{};
    unsigned streamKey{};
    Reserve484::Layout reserve484{};
    std::bitset<192> fromStream{};
    vk::ImageCreateInfo key{};
    ImageInfo recipe{};
    u32 skip=0;
    u32 demand=0;
    u32 cooldown=0;
    u32 misses475=0;
    u64 lastRequest{};
    std::vector<std::unique_ptr<UniqueImage>> blank;
    std::vector<std::unique_ptr<Image>> ready;
};
struct XsStock {
    Reserve484::Plan plan484{};
    std::mutex lock;
    Vulkan::Runtime* owner=nullptr;
    std::vector<XsShape> shapes;
    u64 bytes=0, count=0, requests=0, hits=0, fills=0, failed=0, last=0;
    std::chrono::steady_clock::time_point refill{};
    u64 rawCount{},rawBytes{},created476{};
    std::chrono::steady_clock::time_point sleep476{};
    u64 made475{},us475{},max475{},hits475{},skip475{},last475{};
    std::chrono::steady_clock::time_point pause475{};
};
XsStock& Stock() {
    static XsStock store;
    return store;
}
bool XsTake(Image& dst, const vk::ImageCreateInfo& ci, u32 skip) {
    if (xs_speculative || !dst.info.props.is_block || ci.arrayLayers!=1 ||
        ci.imageType!=vk::ImageType::e2D || ci.extent.depth!=1 || ci.extent.width>256 ||
        ci.extent.height>256 || ci.mipLevels<3 || ci.samples!=vk::SampleCountFlagBits::e1 ||
        !BbImageSuballoc()) return false;
    auto& s=Stock();
    std::unique_ptr<Image> source;
    {
        std::scoped_lock guard{s.lock};
        if (!s.owner) s.owner=dst.runtime;
        if (s.owner!=dst.runtime) return false;
        ++s.requests;
        const auto streamKey=Ahead483::key(dst.info.size.width,dst.info.size.height,dst.info.resources.levels,
            Ahead483::vkCode(unsigned(ci.format)));
        if(Ahead483::mode.load(std::memory_order_relaxed))
            Ahead483::demand(streamKey,Ahead483::serial.load(std::memory_order_relaxed),true);
        auto it=std::find_if(s.shapes.begin(),s.shapes.end(),[&](const auto& x){return x.key==ci;});
        if (it==s.shapes.end()) {
            if (s.shapes.size()>=128) return false;
            auto& p=s.shapes.emplace_back();
            p.streamKey=streamKey;
            p.key=ci; p.recipe=dst.info; p.skip=skip; p.demand=1;p.lastRequest=s.requests;
            return false;
        }
        // Different original sizes can converge after the renderer drops a mip.
        it->streamKey=streamKey;
        it->lastRequest=s.requests;
        it->demand=std::min(16384u,it->demand+1);
        if (it->ready.empty()) {
            it->misses475=std::min(128u,it->misses475+1);
            return false;
        }
        if(Learn482::enabled())it->learn.note(Learn482::frame.load(std::memory_order_relaxed),false);
        source=std::move(it->ready.back());
        it->ready.pop_back();
        ++s.hits; ++s.hits475; --s.count; s.bytes-=source->GetHostImageSize();
    }
    // Swapping the entire deque preserves allocation size, synchronization
    // state and backing addresses. No guest mappings or image views transfer.
    dst.backing_images.swap(source->backing_images);
    dst.backing=&dst.backing_images.front();
    source->backing=nullptr;
    return true;
}
}
// Single-use dedicated color images. The stock never holds guest data or
// records a command. Only the physical resource is moved to a real image.
namespace {
struct ColorShape458 {
    vk::ImageCreateInfo key{};
    unsigned requests{};
    std::vector<std::unique_ptr<UniqueImage>> ready;
};
struct ColorStock458 {
    Vulkan::Runtime* owner{};
    std::vector<ColorShape458> shapes;
    u64 bytes{},count{},hits{},requests{},next{},last{},made{},failed{},cost{},busy{};
};
ColorStock458 colors458;
bool Take458(UniqueImage& dst, Vulkan::Runtime& rt, const vk::ImageCreateInfo& ci) {
    const u32 w=ci.extent.width;
    if(xs_speculative || ci.pNext || ci.queueFamilyIndexCount || ci.pQueueFamilyIndices ||
       (w!=128 && w!=256 && w!=512) || ci.extent.height!=w || ci.extent.depth!=1 ||
       ci.mipLevels!=(w==128?8u:w==256?9u:10u) || ci.arrayLayers!=1 ||
       ci.samples!=vk::SampleCountFlagBits::e1 || ci.imageType!=vk::ImageType::e2D ||
       (ci.format!=vk::Format::eR8G8B8A8Unorm && ci.format!=vk::Format::eR8G8B8A8Uint))return false;
    auto& c=colors458;
    std::scoped_lock lock{Stock().lock};
    if(!c.owner)c.owner=&rt;
    if(c.owner!=&rt)return false;
    ++c.requests;
    c.busy=BbProcessMemory::TickMilliseconds();
    for(auto& s:c.shapes)if(s.key==ci){
        if(s.requests<4096)++s.requests;
        if(s.ready.empty())return false;
        auto& p=s.ready.back();
        if(p->device!=dst.device || p->allocator!=dst.allocator || p->image_ci!=ci)return false;
        const auto size=p->size_bytes;
        dst=std::move(*p);
        dst.size_bytes=size; // UniqueImage::operator= does not transfer this field.
        s.ready.pop_back();
        c.bytes-=size;--c.count;
        if(++c.hits<=3 || c.hits%16==0)
            std::printf("XsColor458 tick=%llu hit=%llu requests=%llu w=%u pending=%llu bytes=%llu\n",
                (unsigned long long)c.busy,(unsigned long long)c.hits,(unsigned long long)c.requests,w,
                (unsigned long long)c.count,(unsigned long long)c.bytes);
        return true;
    }
    // A color chain establishes a compatible format and usage. Prepare
    // only the three square layouts explicitly supported by the cache.
    const auto props=rt.GetInstance().GetPhysicalDevice().getImageFormatProperties2(
        vk::PhysicalDeviceImageFormatInfo2{.format=ci.format,.type=ci.imageType,
            .tiling=ci.tiling,.usage=ci.usage,.flags=ci.flags});
    if(props.result==vk::Result::eSuccess){
        const auto& limits=props.value.imageFormatProperties;
        for(const u32 side:{256u,128u,512u}){
            auto key=ci;
            key.extent.width=key.extent.height=side;
            key.mipLevels=side==128?8u:side==256?9u:10u;
            if(c.shapes.size()>=12 || side>limits.maxExtent.width || side>limits.maxExtent.height ||
               key.mipLevels>limits.maxMipLevels || u64(side)*side*8>limits.maxResourceSize)continue;
            bool known=false;
            for(const auto& other:c.shapes)if(other.key==key){known=true;break;}
            if(!known)c.shapes.push_back({key,side==w?1u:0u,{}});
        }
    }
    std::printf("XsSeed458 tick=%llu format=%u w=%u shapes=%zu\n",
        (unsigned long long)c.busy,unsigned(ci.format),w,c.shapes.size());
    return false;
}
}
// A single speculative allocation during a quiet interval. No guest
// addresses, view objects, or tile layouts are cached by this pool.
void Fill458(const Vulkan::Instance& instance, Vulkan::Runtime& rt, u64 freeBytes, u64 now) {
    auto& c=colors458;
    vk::ImageCreateInfo key{};
    constexpr u64 cap=12_MB;
    std::unique_ptr<UniqueImage> drop;
    {
        std::scoped_lock lock{Stock().lock};
        if(c.owner!=&rt || now<c.next)return;
        c.next=now+24;
        if(now-c.last>=2500){
            c.last=now;
            std::printf("XsColor458 tick=%llu made=%llu us=%llu hit=%llu asked=%llu failed=%llu pending=%llu KiB=%llu\n",
                (unsigned long long)now,(unsigned long long)c.made,(unsigned long long)c.cost,
                (unsigned long long)c.hits,(unsigned long long)c.requests,(unsigned long long)c.failed,
                (unsigned long long)c.count,(unsigned long long)(c.bytes>>10));
        }
        if(freeBytes<416_MB){
            for(auto& s:c.shapes)if(!s.ready.empty()){
                drop=std::move(s.ready.back());s.ready.pop_back();
                c.bytes-=drop->size_bytes;--c.count;break;
            }
            return;
        }
        if(c.count>=24 || freeBytes<528_MB || now<c.busy+150)return;
        unsigned best=0;
        for(auto& s:c.shapes) {
            const auto w=s.key.extent.width;
            const auto max=w==512?4u:w==256?12u:14u;
            const unsigned seed=w==256?6u:w==128?4u:2u;
            if(s.ready.size()>=std::min(max,std::max(seed,1+s.requests/2)) ||
               c.bytes+u64(w)*w*6+65536>cap)continue;
            const auto priority=(seed+std::min(24u,s.requests))*128/(1+s.ready.size());
            if(priority>best){best=priority;key=s.key;}
        }
        if(!best)return;
    }
    VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{};
    vmaGetHeapBudgets(instance.GetAllocator(),budgets);
    u64 blocks=0;
    for(auto& b:budgets)blocks+=b.statistics.blockCount;
    if(blocks>=670 || bb_image_shareable || xs_speculative)return;
    const auto begin=std::chrono::steady_clock::now();
    auto fresh=std::make_unique<UniqueImage>(instance.GetDevice(),instance.GetAllocator());
    {
        struct Reset {~Reset(){xs_speculative=false;}} reset;
        xs_speculative=true;
        fresh->Create(key);
    }
    const u64 us=std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now()-begin).count();
    std::scoped_lock lock{Stock().lock};
    if(c.owner!=&rt)return;
    c.cost+=us;
    if(!*fresh || !fresh->size_bytes || fresh->size_bytes+c.bytes>cap){
        ++c.failed;c.next=now+1000;return;
    }
    for(auto& s:c.shapes)if(s.key==key){
        ++c.made;++c.count;c.bytes+=fresh->size_bytes;
        s.ready.push_back(std::move(fresh));
        if(us>1200)c.next=now+350;
        break;
    }
}
static std::atomic<u64> xs_format_epoch{1};
// Release worker receives only completed images, after removing every native view.
// Recycle only physical allocations. The next Image gets its own guest metadata,
// state, views and the same zero-fill initialization as a fresh shared allocation.
namespace {
bool Enabled472() {
    static const bool active=[] {
        bool enabled=true;
        if(const char* root=std::getenv("BB_GPU_USER_DIR");root && *root) {
            const auto path=std::string(root)+"\\texture-reuse.txt";
            if(auto* f=std::fopen(path.c_str(),"rb")) {
                enabled=std::fgetc(f)!='0';
                std::fclose(f);
            }
        }
        std::printf("XsReuse472 active=%d maxKiB=8192 maxImages=128\n",int(enabled));
        return enabled;
    }();
    return active;
}
bool Shape472(const vk::ImageCreateInfo& ci) {
    return !ci.pNext && !ci.queueFamilyIndexCount && ci.sharingMode==vk::SharingMode::eExclusive &&
        ci.imageType==vk::ImageType::e2D && ci.extent.depth==1 && ci.extent.width<=256 &&
        ci.extent.height<=256 && ci.arrayLayers==1 && ci.samples==vk::SampleCountFlagBits::e1 &&
        ci.tiling==vk::ImageTiling::eOptimal && ci.initialLayout==vk::ImageLayout::eUndefined &&
        ci.format>=vk::Format::eBc1RgbUnormBlock && ci.format<=vk::Format::eBc7SrgbBlock &&
        bool(ci.usage & vk::ImageUsageFlagBits::eTransferDst) && BbImageSuballoc();
}
struct Reuse472 {
    struct Entry {UniqueImage object{}; u64 stamp{};};
    std::array<Entry,128> free{};
    Vulkan::Runtime* owner{};
    std::mutex lock;
    u64 bytes{},count{},accepted{},requests{},hits{},rejects{},expired{},last{};
    void remove(Entry& x,UniqueImage& dst) {
        const auto n=x.object.size_bytes;
        dst=std::move(x.object);
        dst.size_bytes=n;
        --count;bytes-=n;
    }
    bool take(Vulkan::Runtime& rt,UniqueImage& dst,const vk::ImageCreateInfo& ci) {
        if(xs_speculative || !Shape472(ci) || !Enabled472())return false;
        std::scoped_lock guard{lock};
        if(owner && owner!=&rt)return false;
        owner=&rt;
        ++requests;
        if(!count)return false;
        for(auto& x:free) {
            if(!x.object || x.object.allocator!=dst.allocator || x.object.device!=dst.device ||
               x.object.image_ci!=ci)continue;
            remove(x,dst);
            ++hits;
            return true;
        }
        return false;
    }
    void sweep(Vulkan::Runtime& rt,u64 room,bool valid,bool closing=false) {
        if(!Enabled472())return;
        const u64 now=BbProcessMemory::TickMilliseconds();
        const auto rule=XsPressure473::policy(room,valid,XsPressure473::enabled());
        const bool drain=closing || rule.drain;
        std::unique_lock guard{lock};
        if(owner!=&rt)return;
        unsigned budget=drain?128:2;
        for(auto& x:free) {
            if(!count || !budget)break;
            if(!x.object || (!drain && rule.keep(bytes,now,x.stamp)))continue;
            UniqueImage old;
            remove(x,old);
            --budget;++expired;
            guard.unlock();
            old.Destroy();
            guard.lock();
        }
        if(now-last>=2000 || closing) {
            std::printf("XsReuse472 tick=%llu asks=%llu kept=%llu hits=%llu rejects=%llu released=%llu count=%llu KiB=%llu\n",
                (unsigned long long)now,(unsigned long long)requests,(unsigned long long)accepted,
                (unsigned long long)hits,(unsigned long long)rejects,(unsigned long long)expired,
                (unsigned long long)count,(unsigned long long)(bytes>>10));
            last=now;
        }
        if(closing) {
            ASSERT(!bytes && !count);
            owner=nullptr;
            accepted=requests=hits=rejects=expired=last=0;
        }
    }
};
Reuse472& Returned472() { static Reuse472 pool;return pool; }
}
bool Offer472(Vulkan::Runtime& rt,UniqueImage& src,u64 headroom) {
    if(!src || !src.allocation || !src.size_bytes || src.size_bytes>256_KB ||
       !Shape472(src.image_ci) || !Enabled472())return false;
    const auto rule=XsPressure473::policy(headroom,true,XsPressure473::enabled());
    if(!rule.target)return false;
    auto& p=Returned472();
    std::scoped_lock guard{p.lock};
    if(p.owner!=&rt || p.count>=p.free.size() || !rule.admit(p.bytes,src.size_bytes)) {
        ++p.rejects;
        return false;
    }
    for(auto& x:p.free)if(!x.object) {
        const auto n=src.size_bytes;
        x.object=std::move(src);
        x.object.size_bytes=n;
        x.stamp=BbProcessMemory::TickMilliseconds();
        ++p.accepted;++p.count;p.bytes+=n;
        return true;
    }
    return false;
}
void Pressure472(Vulkan::Runtime& rt,u64 room,bool valid) {
    Returned472().sweep(rt,room,valid);
}


#include "prep476.inc"
void XsDropStock(Vulkan::Runtime& runtime) {
    Returned472().sweep(runtime,0,false,true);
    xs_format_epoch.fetch_add(1,std::memory_order_relaxed);
    auto& s=Stock();
    std::scoped_lock guard{s.lock};
    if(colors458.owner==&runtime)colors458=ColorStock458{};
    if (s.owner!=&runtime) return;
    s.made475=s.us475=s.max475=s.hits475=s.skip475=s.last475=0;
    s.pause475={};s.refill={};s.rawCount=s.rawBytes=s.created476=0;s.sleep476={};
    Ahead483::reset();s.plan484={};
    s.shapes.clear(); s.owner=nullptr; s.count=s.bytes=s.requests=s.hits=s.fills=s.failed=s.last=0;
}
void XsRefill(const Vulkan::Instance& instance, Vulkan::Runtime& runtime, Common::SlotVector<ImageView>& slots) {
    auto& s=Stock();
    using Clock=std::chrono::steady_clock;
    const auto begin=Clock::now();
    static thread_local Clock::time_point check458{};
    if(begin>=check458) {
        check458=begin+std::chrono::milliseconds(20);
        const auto budget458=BbProcessMemory::Get();
        Pressure472(runtime,budget458.available_commit,budget458.app_info_valid);
        if(budget458.app_info_valid)Fill458(instance,runtime,budget458.available_commit,BbProcessMemory::TickMilliseconds());
    }
    {
        std::scoped_lock guard{s.lock};
        if (s.owner!=&runtime || begin-s.refill<std::chrono::milliseconds(12)) return;
        s.refill=begin;
        const auto now=BbProcessMemory::TickMilliseconds();
        if(now-s.last>=5000){
            std::printf("XsStock tick=%llu requests=%llu hits=%llu filled=%llu failed=%llu pending=%llu bytes=%llu\n",
                (unsigned long long)now,(unsigned long long)s.requests,(unsigned long long)s.hits,
                (unsigned long long)s.fills,(unsigned long long)s.failed,(unsigned long long)s.count,(unsigned long long)s.bytes);
            s.last=now;
        }
        if(s.bytes>=(Enabled472()?16_MB:24_MB) || s.count>=(Enabled472()?256u:384u)) return;
    }
    const auto app=BbProcessMemory::Get();
    const auto dt=Stream475::priorUs.load(std::memory_order_relaxed);
    const auto plan=Stream475::plan(app.available_commit,app.app_bytes,app.app_info_valid,Enabled472(),dt);
    {
        std::scoped_lock guard{s.lock};
        const auto now=BbProcessMemory::TickMilliseconds();
        if(now-s.last475>=2000) {
            std::printf("XsStock475 tick=%llu room=%llu made=%llu hit=%llu us=%llu peak_us=%llu paused=%llu left=%llu cap=%u\n",
                (unsigned long long)now,(unsigned long long)(app.available_commit>>20),
                (unsigned long long)s.made475,(unsigned long long)s.hits475,(unsigned long long)s.us475,
                (unsigned long long)s.max475,(unsigned long long)s.skip475,(unsigned long long)s.count,plan.images);
            std::printf("XsReserve476 tick=%llu blanks=%llu KiB=%llu totalKiB=%llu created=%llu\n",
              (unsigned long long)now,(unsigned long long)s.rawCount,(unsigned long long)(s.rawBytes>>10),
              (unsigned long long)((s.rawBytes+s.bytes)>>10),(unsigned long long)s.created476);
            s.last475=now;
            s.made475=s.us475=s.max475=s.hits475=s.skip475=0;
        }
        if(dt>21000)s.pause475=begin+std::chrono::milliseconds(48);
        if(!plan.limit || begin<s.pause475){++s.skip475;return;}
    }
    for(unsigned i=0;i<plan.limit && Clock::now()-begin<std::chrono::microseconds(plan.us);++i){
        ImageInfo info{};
        u32 skip=0;
        size_t j=0;
        {
            std::scoped_lock guard{s.lock};
            if(s.owner!=&runtime || s.bytes+256_KB>plan.bytes || s.count>=plan.images ||
               (s.rawCount && (s.bytes+s.rawBytes+256_KB>16_MB || s.count+s.rawCount>=256)))return;
            if(Ahead483::mode.load(std::memory_order_relaxed)==3){
                // Leave the predicted share free even with no blanks yet.
                const auto spare=Reserve484::unit*s.plan484.allocated;
                if(s.bytes+spare+256_KB>16_MB)return;
            }
            double best=0;
            for(size_t k=0;k<s.shapes.size();++k) {
                auto& x=s.shapes[k];
                if(x.cooldown){--x.cooldown;continue;}
                if(x.demand<3 || x.ready.size()+x.blank.size()>=std::min(144u,2+x.demand/2))continue;
                // Recent misses take priority. Keep fallback shapes in the mix.
                const double score=double(std::min(x.demand,512u)+x.misses475*16u)/(x.ready.size()+1);
                if(score>best){j=k;best=score;}
            }
            if (!best) return;
            info=s.shapes[j].recipe;
            skip=s.shapes[j].skip;
        }
        if(!xs506_claim(XS506_IMAGE,256,app.available_commit>>20))return;
        const auto start475=Clock::now();
        std::unique_ptr<Image> spare;
        {
            struct Reset { ~Reset(){xs_speculative=false;} } reset;
            xs_speculative=true;
            spare=std::make_unique<Image>(instance,runtime,slots,info,skip);
        }
        std::scoped_lock guard{s.lock};
        if(!spare->backing || !spare->backing->image){
            s.refill+=std::chrono::milliseconds(200);s.shapes[j].cooldown=12;++s.failed;return;
        }
        const u64 cost=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start475).count();
        ++s.made475;s.us475+=cost;s.max475=std::max(s.max475,cost);
        if(s.shapes[j].misses475)--s.shapes[j].misses475;
        if(cost>600)s.pause475=Clock::now()+std::chrono::milliseconds(120);
        ++s.fills;++s.count;s.bytes+=spare->GetHostImageSize();
        s.shapes[j].ready.push_back(std::move(spare));
    }
}

void UniqueImage::Create(const vk::ImageCreateInfo& image_ci) {
    this->image_ci = image_ci;
    ASSERT(!image);
    const VmaAllocationCreateInfo alloc_ci = {
        .flags = VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT,
        .usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
        .requiredFlags = 0,
        .preferredFlags = 0,
        .pool = VK_NULL_HANDLE,
        .pUserData = nullptr,
    };

    const VkImageCreateInfo image_ci_unsafe = static_cast<VkImageCreateInfo>(image_ci);
    const auto allocation_name = fmt::format("Image {}x{}x{} {} layers={} mips={}",
        image_ci.extent.width, image_ci.extent.height, image_ci.extent.depth,
        vk::to_string(image_ci.format), image_ci.arrayLayers, image_ci.mipLevels);
    const BbMemoryLedger::Scope ledger_owner{allocation_name};
    VkImage unsafe_image{};
    VmaAllocationInfo alloc_info{};
    // XStation 2026-11-21: shared blocks, not one memory object (D3D12 heap) per image: Dozen prefers a dedicated
    // allocation for every optimal-tiling image, and the Xbox refused new heaps at about 1,260 of them (two crashes
    // on world loads with app memory to spare). Plain requirements (no dedicated preference): VMA suballocates,
    // and only images over half a block (BB_VMA_BLOCK_MB) get their own. BB_IMAGE_SUBALLOC=1 only (test).
    const bool suballoc = BbImageSuballoc();
    static std::atomic<int> suballoc_noted{0};
    if (suballoc && !suballoc_noted.exchange(1)) {
        std::printf("GPU image memory: images share memory blocks (not one heap each)\n");
    }
    VmaAllocatorInfo vma_info{};
    vmaGetAllocatorInfo(allocator, &vma_info);
    const auto create = [&](const VmaAllocationCreateInfo& ci) -> VkResult {
        if (!suballoc || !bb_image_shareable) {
            return vmaCreateImage(allocator, &image_ci_unsafe, &ci, &unsafe_image, &allocation,
                                  &alloc_info);
        }
        const auto& api = VULKAN_HPP_DEFAULT_DISPATCHER;
        VkImage created{};
        VkResult r = api.vkCreateImage(vma_info.device, &image_ci_unsafe, nullptr, &created);
        if (r != VK_SUCCESS) {
            return r;
        }
        VkMemoryRequirements requirements{};
        api.vkGetImageMemoryRequirements(vma_info.device, created, &requirements);
        VmaAllocationCreateInfo plain = ci;
        if (xs_speculative && bb_image_shareable && requirements.size>256_KB &&
            Ahead483::mode.load(std::memory_order_relaxed)==3){
            // Decline before binding or recording the first clear. The active
            // renderer must never drop an image with commands in flight.
            api.vkDestroyImage(vma_info.device,created,nullptr);
            return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        }
        if (xs_speculative) plain.flags |= VMA_ALLOCATION_CREATE_NEVER_ALLOCATE_BIT;
        plain.usage = VMA_MEMORY_USAGE_UNKNOWN; // the AUTO usages need vmaCreateImage
        plain.preferredFlags |= VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        VmaAllocation memory{};
        r = vmaAllocateMemory(allocator, &requirements, &plain, &memory, &alloc_info);
        if (r == VK_SUCCESS) {
            r = vmaBindImageMemory(allocator, memory, created);
        }
        if (r != VK_SUCCESS) {
            if (memory) {
                vmaFreeMemory(allocator, memory);
            }
            api.vkDestroyImage(vma_info.device, created, nullptr);
            return r;
        }
        unsafe_image = created;
        allocation = memory;
        return VK_SUCCESS;
    };
    VkResult result = create(alloc_ci);
    if (xs_speculative && result!=VK_SUCCESS) return;
    if (result == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
        // bbport: VRAM full (6 GB cards, high resolutions). Past the budget the driver keeps the
        // image in system memory, which is slower but no crash.
        Vulkan::NoteOverBudget("image");
        VmaAllocationCreateInfo over_budget = alloc_ci;
        over_budget.flags &= ~VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT;
        result = create(over_budget);
        // bbport (pager, 2026-11-03; TLOU 2026-10-31): on the Xbox the image's memory is the same
        // commit as guest memory: cold guest memory goes to the pager's file, then a retry.
        for (int attempt = 0; attempt < 3 && result == VK_ERROR_OUT_OF_DEVICE_MEMORY; ++attempt) {
            if (!runtime_memory_make_room(u64(128) << 20 << attempt)) {
                break;
            }
            result = create(over_budget);
        }
        if (result != VK_SUCCESS) {
            BbLogImageAllocation(allocator, "failed", result);
        }
    }
    ASSERT_MSG(result == VK_SUCCESS,
               "Failed allocating image {} {}x{}x{} layers={} mips={} usage={} flags={}: {}",
               vk::to_string(image_ci.format),image_ci.extent.width,image_ci.extent.height,
               image_ci.extent.depth,image_ci.arrayLayers,image_ci.mipLevels,
               vk::to_string(image_ci.usage),vk::to_string(image_ci.flags),
               vk::to_string(vk::Result{result}));
    image = vk::Image{unsafe_image};
    size_bytes = alloc_info.size;
    vmaSetAllocationName(allocator, allocation, allocation_name.c_str());
    BbMemoryLedger::Resource("create","image",allocator,allocation,0,u32(image_ci.usage));
}

Image::Image(const Vulkan::Instance& instance, Vulkan::Runtime& runtime_,
             Common::SlotVector<ImageView>& slot_image_views_, const ImageInfo& info_)
    : Image(instance, runtime_, slot_image_views_, info_, 0) {}
Image::Image(const Vulkan::Instance& instance, Vulkan::Runtime& runtime_,
             Common::SlotVector<ImageView>& slot_image_views_, const ImageInfo& info_,
             u32 host_skip)
    : guest_begin{info_.guest_address}, guest_end{info_.guest_address + info_.guest_size},
      info{info_}, runtime{&runtime_}, slot_image_views{&slot_image_views_} {
    BbStats::Timer timer{BbStats::t_image_create};
    if (info.pixel_format == vk::Format::eUndefined) {
        return;
    }
    usage.host_skip = host_skip;

    image_uid = global_image_uid.Next();
    mip_hashes.resize(info.resources.levels);
    vk::ImageCreateFlags flags{vk::ImageCreateFlagBits::eMutableFormat |
                               vk::ImageCreateFlagBits::eExtendedUsage};
    if (info.props.is_volume) {
        flags |= vk::ImageCreateFlagBits::e2DArrayCompatible;
        if (instance.Is2dViewOf3dSupported()) {
            flags |= vk::ImageCreateFlagBits::e2DViewCompatibleEXT;
        }
    }
    if (info.props.is_block && instance.IsBlockTexelViewSupported()) {
        flags |= vk::ImageCreateFlagBits::eBlockTexelViewCompatible;
    }

    usage_flags = ImageUsageFlags(instance, info);
    format_features = FormatFeatureFlags(usage_flags);
    if (info.props.is_depth) {
        aspect_mask = vk::ImageAspectFlagBits::eDepth;
        if (info.props.has_stencil) {
            aspect_mask |= vk::ImageAspectFlagBits::eStencil;
        }
    }

    constexpr auto tiling = vk::ImageTiling::eOptimal;
    const auto supported_format = instance.GetSupportedFormat(info.pixel_format, format_features);
    vk::PhysicalDeviceImageFormatInfo2 format_info{
        .format = supported_format,
        .type = ConvertImageType(info.type),
        .tiling = tiling,
        .usage = usage_flags,
        .flags = flags,
    };
    // A physical device query depends on format, type, tiling, usage
    // and create flags. Cache successful results with no extension chain.
    const auto physical=instance.GetPhysicalDevice();
    const auto query_format=[&] {
        using Result=decltype(physical.getImageFormatProperties2(format_info));
        struct Entry {
            vk::PhysicalDevice device;
            vk::PhysicalDeviceImageFormatInfo2 key;
            Result result;
        };
        static thread_local std::vector<Entry> cache;
        static thread_local u64 generation=0;
        const auto epoch=xs_format_epoch.load(std::memory_order_relaxed);
        if (generation!=epoch) {cache.clear();generation=epoch;}
        if(format_info.pNext) return physical.getImageFormatProperties2(format_info);
        for(const auto& entry:cache)
            if(entry.device==physical && entry.key==format_info)return entry.result;
        auto result=physical.getImageFormatProperties2(format_info);
        if(result.result==vk::Result::eSuccess && !result.value.pNext && cache.size()<64)
            cache.push_back({physical,format_info,result});
        return result;
    };
    auto image_format_properties=query_format();
    // bbport: storage usage is speculative (see ImageUsageFlags). Drivers that refuse it for a
    // format (AMD's Windows driver for BC6H) get the image without it: creating the unsupported
    // combination anyway loses the device a few frames later.
    if (image_format_properties.result == vk::Result::eErrorFormatNotSupported &&
        (usage_flags & vk::ImageUsageFlagBits::eStorage)) {
        format_info.usage = usage_flags & ~vk::ImageUsageFlagBits::eStorage;
        image_format_properties = query_format();
        if (image_format_properties.result == vk::Result::eSuccess) {
            usage_flags = format_info.usage;
            format_features = FormatFeatureFlags(usage_flags);
        } else {
            format_info.usage = usage_flags;
        }
    }
    if (image_format_properties.result == vk::Result::eErrorFormatNotSupported) {
        LOG_ERROR(Render_Vulkan, "image format {} type {} is not supported (flags {}, usage {})",
                  vk::to_string(supported_format), vk::to_string(format_info.type),
                  vk::to_string(format_info.flags), vk::to_string(format_info.usage));
    }
    supported_samples = image_format_properties.result == vk::Result::eSuccess
                            ? image_format_properties.value.imageFormatProperties.sampleCounts
                            : vk::SampleCountFlagBits::e1;

    const vk::ImageCreateInfo image_ci = {
        .flags = flags,
        .imageType = ConvertImageType(info.type),
        .format = supported_format,
        .extent{
            .width = std::max(info.size.width >> host_skip, 1u),
            .height = std::max(info.size.height >> host_skip, 1u),
            .depth = info.size.depth,
        },
        .mipLevels = static_cast<u32>(info.resources.levels) - host_skip,
        .arrayLayers = static_cast<u32>(info.resources.layers),
        .samples = LiverpoolToVK::NumSamples(info.num_samples, supported_samples),
        .tiling = tiling,
        .usage = usage_flags,
        .initialLayout = vk::ImageLayout::eUndefined,
    };

    if(XsTake(*this,image_ci,host_skip)){stats476.ready.fetch_add(1,std::memory_order_relaxed);return;}
    backing = &backing_images.emplace_back();
    backing->num_samples = info.num_samples;
    backing->image = UniqueImage{instance.GetDevice(), instance.GetAllocator()};
    // XStation 2026-11-23 (layered_own_heap.py, build 18): multi-layer compressed images keep their own heap.
    static const bool bb_share_layered = [] {
        const char* env = std::getenv("BB_SHARE_LAYERED");
        return env && env[0] == '1';
    }();
    bb_image_shareable = info.props.is_block && (info.resources.layers <= 1 || bb_share_layered);
    const bool bb_layered_shared = bb_image_shareable && info.resources.layers > 1;
    if(!host_skip && !info.props.is_block && info.num_samples==1 && Take458(backing->image,*runtime,image_ci))return;
    // Only recycle when the original zero buffer exists. No stale texels
    // are exposed if initialization could not allocate the clear source.
    static std::atomic<bool> zeroReady472{false};
    const bool eligible=!xs_speculative && bb_image_shareable && zeroReady472.load(std::memory_order_acquire);
    if(eligible && Returned472().take(*runtime,backing->image,image_ci))
        stats476.recycled.fetch_add(1,std::memory_order_relaxed);
    else if(eligible && Take476(*runtime,backing->image,image_ci))
        stats476.blank.fetch_add(1,std::memory_order_relaxed);
    else if(xs_speculative)backing->image.Create(image_ci);
    else {
        const auto t=std::chrono::steady_clock::now();
        backing->image.Create(image_ci);
        const u64 us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-t).count();
        const bool bc=eligible && Shape472(image_ci);
        (bc ? stats476.cold : stats476.other).fetch_add(1,std::memory_order_relaxed);
        (bc ? stats476.coldUs : stats476.otherUs).fetch_add(us,std::memory_order_relaxed);
    }
    bb_image_shareable = false;
    if (!backing->image && xs_speculative) return;
    if (info.props.is_block && info.resources.layers > 1) {
        static std::atomic<int> placement_lines{0};
        if (placement_lines.fetch_add(1) < 600) {
            VmaAllocationInfo ai{};
            vmaGetAllocationInfo(backing->image.allocator, backing->image.allocation, &ai);
            std::printf("Layered placement: %#llx %s %ux%u, %u levels, %u layers: %s, memory %#llx offset %#llx size "
                        "%#llx\n",
                        (unsigned long long)info.guest_address, vk::to_string(image_ci.format).c_str(),
                        info.size.width, info.size.height, info.resources.levels, info.resources.layers,
                        bb_layered_shared ? "shared" : "own heap",
                        (unsigned long long)reinterpret_cast<uintptr_t>(ai.deviceMemory),
                        (unsigned long long)ai.offset, (unsigned long long)ai.size);
            std::fflush(stdout);
        }
    }
    // XStation 2026-11-21: in a shared block (BbImageSuballoc) the image starts with whatever was there; zeros once,
    // before any use, as a fresh heap had (the first shared-block test, without this, broke guest data in 55 s).
    // Block-compressed images can't be cleared; they are uploaded whole from the guest.
    // 2026-11-21 (seventh version): every image in a shared block starts as zeros, as a fresh heap was. The fifth
    // version cleared only drawable ones and the Hunter's Dream showed rainbow glows (old bytes in light textures).
    // Depth and multisampled images: a clear. All others (compressed ones too): a copy from a zeroed buffer
    // (images over 16 MiB are never in a shared block: VMA gives them their own above half a 16 MiB block).
    constexpr vk::DeviceSize kZeroBytes = 16ull << 20;
    // XStation 2026-12-28: the buffer of zeros has 4 MiB (was 16, for good); a larger level is filled in pieces.
    static const vk::DeviceSize kZeroBuffer = [] {
        const char* test = std::getenv("XS_ZERO_KB"); // tests: a smaller one, so that every size is split
        const auto kib = test ? std::strtoull(test, nullptr, 10) : 0;
        return kib >= 64 && kib <= 16384 ? vk::DeviceSize(kib) << 10 : vk::DeviceSize(4) << 20;
    }();
    const bool depth = bool(aspect_mask & (vk::ImageAspectFlagBits::eDepth | vk::ImageAspectFlagBits::eStencil));
    const bool multisampled = image_ci.samples != vk::SampleCountFlagBits::e1;
    const bool by_clear = depth || multisampled;
    // Eighth version: only block-compressed images share blocks, so only they are zeroed (by the copy).
    if (BbImageSuballoc() && info.props.is_block && !by_clear && (usage_flags & vk::ImageUsageFlagBits::eTransferDst) &&
        backing->image.size_bytes <= kZeroBytes) {
        static std::mutex zero_lock;
        static VkBuffer zero_buffer = VK_NULL_HANDLE;
        static VmaAllocation zero_allocation = VK_NULL_HANDLE;
        static bool zero_filled = false;
        bool fill_now = false;
        if (!by_clear) {
            std::scoped_lock lock{zero_lock};
            if (!zero_buffer) {
                const VkBufferCreateInfo buffer_ci{
                    .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
                    .size = kZeroBuffer,
                    .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                };
                const VmaAllocationCreateInfo zero_ci{.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
                if (vmaCreateBuffer(instance.GetAllocator(), &buffer_ci, &zero_ci, &zero_buffer,
                                    &zero_allocation, nullptr) != VK_SUCCESS) {
                    zero_buffer = VK_NULL_HANDLE;
                }
            }
            if (zero_buffer && !zero_filled) {
                zero_filled = fill_now = true;
            }
        }
        if (by_clear || zero_buffer) {
            auto& scheduler = runtime->GetScheduler();
            scheduler.EndRendering();
            const vk::ImageSubresourceRange range{aspect_mask, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
            std::vector<vk::BufferImageCopy> copies;
            if (!by_clear) {
                const vk::Extent3D extent = image_ci.extent;
                const auto block = vk::blockExtent(image_ci.format);
                const auto blockBytes = vk::blockSize(image_ci.format);
                for (u32 level = 0; level < image_ci.mipLevels; ++level) {
                    // All bytes in this source are zero. A different stride is safe
                    // for each mip as long as the entire region fits in the buffer.
                    const u32 level_width = std::max(extent.width >> level, 1u);
                    const u32 level_height = std::max(extent.height >> level, 1u);
                    const u32 level_depth = std::max(extent.depth >> level, 1u);
                    const auto layout = XsTransfer::Plan(level_width, level_height, level_depth,
                        image_ci.arrayLayers, blockBytes, block[0], block[1]);
                    const bool padded = block[2] == 1 && layout.size && layout.size <= kZeroBuffer;
                    if (!padded) {
                        const bool split = block[2] == 1 && XsZero::Split(level_width, level_height, level_depth,
                            image_ci.arrayLayers, blockBytes, block[0], block[1], kZeroBuffer, [&](const XsZero::Piece& p) {
                                copies.push_back(vk::BufferImageCopy{
                                    .bufferOffset = 0,
                                    .bufferRowLength = p.layout.row,
                                    .bufferImageHeight = p.layout.height,
                                    .imageSubresource{aspect_mask, level, p.layer, p.layers},
                                    .imageOffset{0, s32(p.y), s32(p.z)},
                                    .imageExtent{level_width, p.height, p.depth},
                                });
                            });
                        ASSERT_MSG(split, "No way to zero a level of {}x{}x{}", level_width, level_height, level_depth);
                        continue;
                    }
                    copies.push_back(vk::BufferImageCopy{
                        .bufferOffset = 0,
                        .bufferRowLength = padded ? layout.row : 0u,
                        .bufferImageHeight = padded ? layout.height : 0u,
                        .imageSubresource{aspect_mask, level, 0, image_ci.arrayLayers},
                        .imageOffset{0, 0, 0},
                        .imageExtent{std::max(extent.width >> level, 1u), std::max(extent.height >> level, 1u),
                                     std::max(extent.depth >> level, 1u)},
                    });
                }
            }
            // Restrict elision to local, single-layer BC textures. The first
            // use of the global zero buffer and all speculative work stay intact.
            const auto ticket480=eligible && !fill_now && !by_clear && Shape472(image_ci) &&
                scheduler.IsRecordingDeferred()?First480::arm(image_uid):0;
            scheduler.Record([ticket480,image = GetImage(), range, depth, by_clear, fill_now, copies = std::move(copies),
                              zero = vk::Buffer{zero_buffer}](vk::CommandBuffer cmdbuf) {
                if (fill_now) {
                    cmdbuf.fillBuffer(zero, 0, VK_WHOLE_SIZE, 0);
                    const vk::MemoryBarrier2 filled{
                        .srcStageMask = vk::PipelineStageFlagBits2::eAllTransfer,
                        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
                        .dstStageMask = vk::PipelineStageFlagBits2::eAllTransfer,
                        .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
                    };
                    cmdbuf.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &filled});
                }
                const vk::ImageMemoryBarrier2 barrier{
                    .srcStageMask = vk::PipelineStageFlagBits2::eNone,
                    .srcAccessMask = vk::AccessFlagBits2::eNone,
                    .dstStageMask = vk::PipelineStageFlagBits2::eAllTransfer,
                    .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
                    .oldLayout = vk::ImageLayout::eUndefined,
                    .newLayout = vk::ImageLayout::eTransferDstOptimal,
                    .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                    .image = image,
                    .subresourceRange = range,
                };
                cmdbuf.pipelineBarrier2(vk::DependencyInfo{
                    .imageMemoryBarrierCount = 1,
                    .pImageMemoryBarriers = &barrier,
                });
                if (!by_clear) {
                    if(!First480::omit(ticket480))
                        cmdbuf.copyBufferToImage(zero, image, vk::ImageLayout::eTransferDstOptimal, copies);
                } else if (depth) {
                    cmdbuf.clearDepthStencilImage(image, vk::ImageLayout::eTransferDstOptimal,
                                                  vk::ClearDepthStencilValue{0.0f, 0u}, range);
                } else {
                    cmdbuf.clearColorImage(image, vk::ImageLayout::eTransferDstOptimal,
                                           vk::ClearColorValue{}, range);
                }
            });
            if(fill_now)zeroReady472.store(true,std::memory_order_release);
            backing->state = State{
                .pl_stage = vk::PipelineStageFlagBits2::eAllTransfer,
                .access_mask = vk::AccessFlagBits2::eTransferWrite,
                .layout = vk::ImageLayout::eTransferDstOptimal,
            };
        }
    }

    Vulkan::SetObjectName(instance.GetDevice(), GetImage(),
                          "Image {}x{}x{} {} {} {:#x}:{:#x} L:{} M:{} S:{}", info.size.width,
                          info.size.height, info.size.depth, AmdGpu::NameOf(info.tile_mode),
                          vk::to_string(info.pixel_format), info.guest_address, info.guest_size,
                          info.resources.layers, info.resources.levels, info.num_samples);
}

static void BbTwinsRelease(Image& image); // audit 2026-12-05
Image::~Image() {
    if(info.props.is_block)First480::use(image_uid);
    BbTwinsRelease(*this);
}

// XStation 2026-11-21 (twin.py in Bloodborne-AllocFallback-20261121): see there.
thread_local bool bb_twin_allowed = false;
static int BbTwinFamily(vk::Format f, u32& bytes) {
    using F = vk::Format;
    switch (f) {
    case F::eR32Sfloat: case F::eR32Uint: case F::eR32Sint:
        bytes = 4; return 1;
    case F::eR8G8B8A8Unorm: case F::eR8G8B8A8Snorm: case F::eR8G8B8A8Uint: case F::eR8G8B8A8Sint:
    case F::eR8G8B8A8Srgb: case F::eB8G8R8A8Unorm: case F::eB8G8R8A8Srgb: case F::eA8B8G8R8UnormPack32:
    case F::eA8B8G8R8SrgbPack32:
        bytes = 4; return 2;
    case F::eR16G16Unorm: case F::eR16G16Snorm: case F::eR16G16Uint: case F::eR16G16Sint: case F::eR16G16Sfloat:
        bytes = 4; return 3;
    case F::eA2B10G10R10UnormPack32: case F::eA2B10G10R10UintPack32: case F::eA2R10G10B10UnormPack32:
        bytes = 4; return 4;
    case F::eB10G11R11UfloatPack32:
        bytes = 4; return 5;
    case F::eR32G32Sfloat: case F::eR32G32Uint: case F::eR32G32Sint:
        bytes = 8; return 7;
    case F::eR16G16B16A16Unorm: case F::eR16G16B16A16Snorm: case F::eR16G16B16A16Uint:
    case F::eR16G16B16A16Sint: case F::eR16G16B16A16Sfloat:
        bytes = 8; return 8;
    case F::eR16Unorm: case F::eR16Snorm: case F::eR16Uint: case F::eR16Sint: case F::eR16Sfloat:
        bytes = 2; return 9;
    case F::eR8G8Unorm: case F::eR8G8Snorm: case F::eR8G8Uint: case F::eR8G8Sint:
        bytes = 2; return 10;
    default:
        bytes = 0; return 0;
    }
}

// True when a view of `view_format` on this image needs a twin (another cast family, same bytes per texel).
bool BbNeedsTwin(const Image& image, vk::Format view_format) {
    if (!image.backing || image.info.props.is_depth || image.info.num_samples > 1) {
        return false;
    }
    u32 image_bytes = 0, view_bytes = 0;
    const int image_family = BbTwinFamily(image.backing->image.image_ci.format, image_bytes);
    const int view_family = BbTwinFamily(view_format, view_bytes);
    return image_family && view_family && image_family != view_family && image_bytes == view_bytes;
}

namespace {
struct BbTwin {
    std::unique_ptr<Image> image;
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    vk::DeviceSize bytes = 0;
};
std::mutex bb_twin_lock;
std::map<std::pair<u64, int>, BbTwin> bb_twins; // (image uid, view format)
std::set<VkImageView> bb_twin_views;         // audit 2026-12-05: views of twins (BbIsTwinView)
std::atomic<u32> bb_twin_live{0};
} // namespace

// The twin's view, after recording the copy of this image's bits into it; nullptr: no twin (the caller goes on).
static ImageView* BbTwinView(Image& source, const ImageViewInfo& view_info) {
    std::scoped_lock lock{bb_twin_lock};
    const auto key = std::make_pair(source.image_uid, int(view_info.format));
    auto it = bb_twins.find(key);
    const vk::ImageCreateInfo& ci = source.backing->image.image_ci;
    u32 texel = 0;
    BbTwinFamily(view_info.format, texel);
    if (it == bb_twins.end()) {
        if (bb_twins.size() >= 256) { // audit 2026-12-05: was 64, and twins were never freed
            static std::atomic<bool> noted{false};
            if (!noted.exchange(true)) {
                std::printf("Image twin: 256 twins live; further views use the image's own format\n");
            }
            return nullptr;
        }
        vk::DeviceSize bytes = 0;
        for (u32 level = 0; level < ci.mipLevels; ++level) {
            const auto layout = XsTransfer::Plan(std::max(ci.extent.width >> level, 1u),
                std::max(ci.extent.height >> level, 1u), std::max(ci.extent.depth >> level, 1u),
                ci.arrayLayers, texel);
            if (!layout.size || layout.size > UINT64_MAX - bytes - 65535) return nullptr;
            bytes += layout.size;
        }
        bytes = (bytes + 0xffff) & ~vk::DeviceSize(0xffff);
        BbTwin twin;
        ImageInfo twin_info = source.info;
        // Mirror physical capacity even before the guest requests the last mip.
        twin_info.resources.levels=ci.mipLevels+u32(source.usage.host_skip);
        twin_info.pixel_format = view_info.format;
        twin.image = std::make_unique<Image>(source.runtime->GetInstance(), *source.runtime, *source.slot_image_views,
                                             twin_info, u32(source.usage.host_skip));
        const vk::ImageCreateInfo& tci = twin.image->backing->image.image_ci;
        if (tci.extent != ci.extent || tci.mipLevels != ci.mipLevels || tci.arrayLayers != ci.arrayLayers ||
            tci.format != view_info.format) {
            return nullptr; // another shape or a substituted format: no bit copy
        }
        const VkBufferCreateInfo buffer_ci{
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = bytes,
            .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        };
        const VmaAllocationCreateInfo alloc_ci{.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
        if (vmaCreateBuffer(source.runtime->GetInstance().GetAllocator(), &buffer_ci, &alloc_ci, &twin.buffer,
                            &twin.allocation, nullptr) != VK_SUCCESS) {
            return nullptr;
        }
        twin.bytes = bytes;
        const auto pitch = XsTransfer::Plan(ci.extent.width, ci.extent.height, ci.extent.depth, ci.arrayLayers, texel);
        std::printf("XsTwin225 width=%u height=%u pitch=%u bytes=%llu\n",
                    ci.extent.width, ci.extent.height, pitch.row*texel, (unsigned long long)bytes);
        std::printf("Image twin: %s reads of a %s image %ux%u go through a copy\n",
                    vk::to_string(view_info.format).c_str(), vk::to_string(ci.format).c_str(), ci.extent.width,
                    ci.extent.height);
        std::fflush(stdout);
        it = bb_twins.emplace(key, std::move(twin)).first;
        ++bb_twin_live;
    }
    BbTwin& twin = it->second;
    Image& target = *twin.image;
    auto& runtime = *source.runtime;
    runtime.GetScheduler().EndRendering();
    bool flush = runtime.Transit(&source, vk::ImageLayout::eTransferSrcOptimal,
                                 vk::PipelineStageFlagBits2::eAllTransfer, vk::AccessFlagBits2::eTransferRead);
    flush |= runtime.Transit(&target, vk::ImageLayout::eTransferDstOptimal, vk::PipelineStageFlagBits2::eAllTransfer,
                             vk::AccessFlagBits2::eTransferWrite);
    if (flush) {
        runtime.FlushBarriers();
    }
    std::vector<vk::BufferImageCopy> copies;
    vk::DeviceSize offset = 0;
    const u32 visible=source.info.resources.levels-u32(source.usage.host_skip);
    for (u32 level = 0; level < std::min(visible,ci.mipLevels); ++level) {
        const vk::Extent3D extent{std::max(ci.extent.width >> level, 1u), std::max(ci.extent.height >> level, 1u),
                                  std::max(ci.extent.depth >> level, 1u)};
        const auto layout = XsTransfer::Plan(extent.width, extent.height, extent.depth,
                                             ci.arrayLayers, texel);
        if (!layout.size || layout.size > UINT64_MAX - offset) return nullptr;
        copies.push_back(vk::BufferImageCopy{
            .bufferOffset = offset,
            .bufferRowLength = layout.row,
            .bufferImageHeight = layout.height,
            .imageSubresource{vk::ImageAspectFlagBits::eColor, level, 0, ci.arrayLayers},
            .imageOffset{0, 0, 0},
            .imageExtent = extent,
        });
        offset += layout.size;
        if (offset > twin.bytes) return nullptr;
    }
    runtime.GetScheduler().Record([src = source.GetImage(), dst = target.GetImage(), buffer = vk::Buffer{twin.buffer},
                                   copies](vk::CommandBuffer cmdbuf) {
        cmdbuf.copyImageToBuffer(src, vk::ImageLayout::eTransferSrcOptimal, buffer, copies);
        const vk::BufferMemoryBarrier2 written{
            .srcStageMask = vk::PipelineStageFlagBits2::eAllTransfer,
            .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllTransfer,
            .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer = buffer,
            .offset = 0,
            .size = VK_WHOLE_SIZE,
        };
        cmdbuf.pipelineBarrier2(vk::DependencyInfo{.bufferMemoryBarrierCount = 1, .pBufferMemoryBarriers = &written});
        cmdbuf.copyBufferToImage(buffer, dst, vk::ImageLayout::eTransferDstOptimal, copies);
    });
    // The rasterizer binds the view in the layout it puts the source in for sampling.
    if (runtime.Transit(&target, vk::ImageLayout::eShaderReadOnlyOptimal, vk::PipelineStageFlagBits2::eAllCommands,
                        vk::AccessFlagBits2::eShaderRead)) {
        runtime.FlushBarriers();
    }
    ImageViewInfo twin_view = view_info;
    ImageView& found = target.FindView(twin_view, false);
    bb_twin_views.insert(VkImageView(*found.image_view)); // under bb_twin_lock
    return &found;
}

// audit 2026-12-05: an image's twins go with it. Runs from the texture cache's deferred delete (the GPU is done
// with the image, and so with the copies made from it).
static void BbTwinsRelease(Image& image) {
    if (!bb_twin_live.load(std::memory_order_relaxed)) {
        return;
    }
    std::vector<BbTwin> gone;
    {
        std::scoped_lock lock{bb_twin_lock};
        for (auto it = bb_twins.begin(); it != bb_twins.end();) {
            if (it->first.first != image.image_uid) {
                ++it;
                continue;
            }
            BbTwin& twin = it->second;
            if (twin.image) {
                for (auto& backing : twin.image->backing_images) {
                    for (const ImageViewId id : backing.image_view_ids) {
                        bb_twin_views.erase(VkImageView(*(*twin.image->slot_image_views)[id].image_view));
                        twin.image->slot_image_views->erase(id);
                    }
                    backing.image_view_ids.clear();
                }
            }
            gone.push_back(std::move(twin));
            it = bb_twins.erase(it);
            --bb_twin_live;
        }
    }
    for (BbTwin& twin : gone) {
        if (twin.buffer) {
            vmaDestroyBuffer(image.runtime->GetInstance().GetAllocator(), twin.buffer, twin.allocation);
        }
        twin.image.reset();
    }
    if (!gone.empty()) { // audit round 3: proof that twins go with their image
        static std::atomic<int> noted{0};
        if (noted.fetch_add(1) < 32) {
            std::printf("Image twin: freed %zu copy twin(s) with image %#llx; %d live\n",
                        gone.size(), (unsigned long long)image.info.guest_address, int(bb_twin_live.load()));
            std::fflush(stdout);
        }
    }
}

// audit 2026-12-05 (audit_carry.py): the bits of `source` into `target` (same shape and bytes per texel), through
// a temporary buffer released after the GPU is done with it. False: not the same shape (nothing recorded).
bool BbCopyBits(Image& source, Image& target) {
    const vk::ImageCreateInfo& ci = source.backing->image.image_ci;
    const vk::ImageCreateInfo& tci = target.backing->image.image_ci;
    if (tci.extent != ci.extent || (target.info.resources.levels-u32(target.usage.host_skip)) != (source.info.resources.levels-u32(source.usage.host_skip)) || tci.arrayLayers != ci.arrayLayers ||
        ci.samples != vk::SampleCountFlagBits::e1 || tci.samples != vk::SampleCountFlagBits::e1) {
        return false;
    }
    u32 texel = 0, target_texel = 0;
    BbTwinFamily(ci.format, texel);
    BbTwinFamily(tci.format, target_texel);
    if (!texel || texel != target_texel) {
        return false;
    }
    std::vector<vk::BufferImageCopy> copies;
    vk::DeviceSize offset = 0;
    const u32 visible=source.info.resources.levels-u32(source.usage.host_skip);
    for (u32 level = 0; level < std::min(visible,ci.mipLevels); ++level) {
        const vk::Extent3D extent{std::max(ci.extent.width >> level, 1u), std::max(ci.extent.height >> level, 1u),
                                  std::max(ci.extent.depth >> level, 1u)};
        const auto layout = XsTransfer::Plan(extent.width, extent.height, extent.depth,
                                             ci.arrayLayers, texel);
        if (!layout.size || layout.size > UINT64_MAX - offset) return false;
        copies.push_back(vk::BufferImageCopy{
            .bufferOffset = offset,
            .bufferRowLength = layout.row,
            .bufferImageHeight = layout.height,
            .imageSubresource{vk::ImageAspectFlagBits::eColor, level, 0, ci.arrayLayers},
            .imageOffset{0, 0, 0},
            .imageExtent = extent,
        });
        offset += layout.size;
    }
    auto& runtime = *source.runtime;
    const VmaAllocator allocator = runtime.GetInstance().GetAllocator();
    const VkBufferCreateInfo buffer_ci{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = offset,
        .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
    };
    const VmaAllocationCreateInfo alloc_ci{.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE};
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    if (vmaCreateBuffer(allocator, &buffer_ci, &alloc_ci, &buffer, &allocation, nullptr) != VK_SUCCESS) {
        return false;
    }
    runtime.GetScheduler().EndRendering();
    bool flush = runtime.Transit(&source, vk::ImageLayout::eTransferSrcOptimal,
                                 vk::PipelineStageFlagBits2::eAllTransfer, vk::AccessFlagBits2::eTransferRead);
    flush |= runtime.Transit(&target, vk::ImageLayout::eTransferDstOptimal, vk::PipelineStageFlagBits2::eAllTransfer,
                             vk::AccessFlagBits2::eTransferWrite);
    if (flush) {
        runtime.FlushBarriers();
    }
    runtime.GetScheduler().Record([src = source.GetImage(), dst = target.GetImage(), staging = vk::Buffer{buffer},
                                   copies](vk::CommandBuffer cmdbuf) {
        cmdbuf.copyImageToBuffer(src, vk::ImageLayout::eTransferSrcOptimal, staging, copies);
        const vk::BufferMemoryBarrier2 written{
            .srcStageMask = vk::PipelineStageFlagBits2::eAllTransfer,
            .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllTransfer,
            .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .buffer = staging,
            .offset = 0,
            .size = VK_WHOLE_SIZE,
        };
        cmdbuf.pipelineBarrier2(vk::DependencyInfo{.bufferMemoryBarrierCount = 1, .pBufferMemoryBarriers = &written});
        cmdbuf.copyBufferToImage(staging, dst, vk::ImageLayout::eTransferDstOptimal, copies);
    });
    runtime.GetScheduler().DeferOperation([allocator, buffer, allocation] {
        vmaDestroyBuffer(allocator, buffer, allocation);
    });
    return true;
}

bool BbIsTwinView(VkImageView view) {
    if (!bb_twin_live.load(std::memory_order_relaxed)) {
        return false;
    }
    std::scoped_lock lock{bb_twin_lock};
    return bb_twin_views.contains(view);
}

ImageView& Image::FindView(const ImageViewInfo& view_info, bool ensure_guest_samples) {
    if (bb_twin_allowed && !view_info.is_storage && BbNeedsTwin(*this, view_info.format)) {
        if (ImageView* twin = BbTwinView(*this, view_info)) {
            return *twin;
        }
    }
    if (ensure_guest_samples && backing->num_samples > 1 != info.num_samples > 1) {
        runtime->SetBackingSamples(this, info.num_samples);
    }
    const auto& view_infos = backing->image_view_infos;
    if (backing->last_view < view_infos.size() && view_infos[backing->last_view] == view_info) {
        return (*slot_image_views)[backing->image_view_ids[backing->last_view]];
    }
    const auto it = std::ranges::find(view_infos, view_info);
    if (it != view_infos.end()) {
        backing->last_view = static_cast<u32>(std::distance(view_infos.begin(), it));
        const auto view_id = backing->image_view_ids[backing->last_view];
        return (*slot_image_views)[view_id];
    }
    const auto view_id = slot_image_views->insert(runtime->GetInstance(), view_info, *this);
    backing->image_view_infos.emplace_back(view_info);
    backing->image_view_ids.emplace_back(view_id);
    return (*slot_image_views)[view_id];
}

void Image::GetBarriers(Barriers& barriers, vk::ImageLayout dst_layout, vk::AccessFlags2 dst_mask,
                        vk::PipelineStageFlags2 dst_stage,
                        std::optional<SubresourceRange> subres_range) {
    if(info.props.is_block)First480::use(image_uid);
    auto& last_state = backing->state;
    auto& subresource_states = backing->subresource_states;
    // bbport (2026-10-28): reduced texture detail. Ranges come in guest levels; the Vulkan image
    // has host_skip fewer (a guest level it leaves out is its finest level).
    // Include reserved native levels in barrier state even before guest exposure.
    const SubresourceExtent resources{backing->image.image_ci.mipLevels,
                                      info.resources.layers};
    if (usage.host_skip && subres_range) {
        const u32 skip = usage.host_skip;
        const u32 end = subres_range->base.level + subres_range->extent.levels;
        const u32 base = subres_range->base.level > skip ? subres_range->base.level - skip : 0;
        subres_range->base.level = base;
        subres_range->extent.levels = end > skip + base ? end - skip - base : 1;
    }
    const bool needs_partial_transition =
        subres_range &&
        (subres_range->base != SubresourceBase{} || subres_range->extent != resources);
    const bool partially_transited = !subresource_states.empty();

    if (needs_partial_transition || partially_transited) {
        if (!partially_transited) {
            subresource_states.resize(resources.levels * resources.layers);
            std::fill(subresource_states.begin(), subresource_states.end(), last_state);
        }

        // In case of partial transition, we need to change the specified subresources only.
        // Otherwise all subresources need to be set to the same state so we can use a full
        // resource transition for the next time.
        const auto mips =
            needs_partial_transition
                ? std::ranges::views::iota(subres_range->base.level,
                                           subres_range->base.level + subres_range->extent.levels)
                : std::views::iota(0u, resources.levels);
        const auto layers =
            needs_partial_transition
                ? std::ranges::views::iota(subres_range->base.layer,
                                           subres_range->base.layer + subres_range->extent.layers)
                : std::views::iota(0u, info.resources.layers);

        for (u32 mip : mips) {
            for (u32 layer : layers) {
                // NOTE: these loops may produce a lot of small barriers.
                // If this becomes a problem, we can optimize it by merging adjacent barriers.
                const auto subres_idx = mip * info.resources.layers + layer;
                ASSERT(subres_idx < subresource_states.size());
                auto& state = subresource_states[subres_idx];

                constexpr auto write_flags = vk::AccessFlagBits2::eTransferWrite |
                                             vk::AccessFlagBits2::eShaderWrite |
                                             vk::AccessFlagBits2::eMemoryWrite;
                const bool is_write = static_cast<bool>(state.access_mask & write_flags);
                if (state.layout != dst_layout || state.access_mask != dst_mask || is_write) {
                    barriers.emplace_back(vk::ImageMemoryBarrier2{
                        .srcStageMask = state.pl_stage,
                        .srcAccessMask = state.access_mask,
                        .dstStageMask = dst_stage,
                        .dstAccessMask = dst_mask,
                        .oldLayout = state.layout,
                        .newLayout = dst_layout,
                        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                        .image = GetImage(),
                        .subresourceRange{
                            .aspectMask = aspect_mask,
                            .baseMipLevel = mip,
                            .levelCount = 1,
                            .baseArrayLayer = layer,
                            .layerCount = 1,
                        },
                    });
                    state.layout = dst_layout;
                    state.access_mask = dst_mask;
                    state.pl_stage = dst_stage;
                }
            }
        }

        if (!needs_partial_transition) {
            subresource_states.clear();
        }
    } else { // Full resource transition
        constexpr auto write_flags = vk::AccessFlagBits2::eTransferWrite |
                                     vk::AccessFlagBits2::eShaderWrite |
                                     vk::AccessFlagBits2::eMemoryWrite;
        const bool is_write = static_cast<bool>(last_state.access_mask & write_flags);
        if (last_state.layout == dst_layout && last_state.access_mask == dst_mask && !is_write) {
            return;
        }

        barriers.emplace_back(vk::ImageMemoryBarrier2{
            .srcStageMask = last_state.pl_stage,
            .srcAccessMask = last_state.access_mask,
            .dstStageMask = dst_stage,
            .dstAccessMask = dst_mask,
            .oldLayout = last_state.layout,
            .newLayout = dst_layout,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = GetImage(),
            .subresourceRange{
                .aspectMask = aspect_mask,
                .baseMipLevel = 0,
                .levelCount = VK_REMAINING_MIP_LEVELS,
                .baseArrayLayer = 0,
                .layerCount = VK_REMAINING_ARRAY_LAYERS,
            },
        });
    }

    last_state.layout = dst_layout;
    last_state.access_mask = dst_mask;
    last_state.pl_stage = dst_stage;
}

} // namespace VideoCore
