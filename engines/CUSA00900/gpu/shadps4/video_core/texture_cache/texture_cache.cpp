#include "trace478.h"
#include "batch402.h"
#include "submit474.h"
#include "stream475.h"
#include "pressure473.h"
#include "district340.h"
#include <atomic> // audit item 19
// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "bbport_memory_ledger.h"
#include <xxhash.h>
#include "ahead483.h"
extern "C" std::uint64_t xs_texture_hash483(const std::uint8_t* p,unsigned size){
    return XXH3_64bits(p,size);
}
extern "C" unsigned long long runtime_memory_trim_zero_private(unsigned long long);
extern "C" void runtime_memory_report_committed(void);

#include "bbport_process_memory.h"
#include "bbport_toggles.h"
#include "common/assert.h"
#include "common/debug.h"
#include "common/div_ceil.h"
#include "common/hash.h"
#include "common/scope_exit.h"
#include "core/emulator_settings.h"
#include "core/memory.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/page_manager.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/host_compatibility.h"
#include "video_core/texture_cache/texture_cache.h"
#include "alias329.h"
#include "video_core/texture_cache/tile_manager.h"
#include "bb_xbox_prompts.h"
#include "bb_port_fixes.h" // ports 2026-12-10 app_budget
#include <vk_mem_alloc.h>
#include <thread>
#include <condition_variable>

namespace VideoCore {
extern std::atomic<bool> bb_gc_objects_high;
bool Offer472(Vulkan::Runtime&,UniqueImage&,u64);
bool Prepare476(Vulkan::Runtime&,u64,bool);
void Frame476(u64,u64,u64);
void Pressure472(Vulkan::Runtime&,u64,bool);
bool Eligible472(Image& src) {
    return src.info.props.is_block && src.usage.texture && !src.usage.storage &&
           !src.usage.render_target && !src.usage.depth_target && !src.usage.vo_surface &&
           !src.scene_proxy && !src.IsTracked() &&
           False(src.flags & (ImageFlagBits::GpuModified | ImageFlagBits::GpuDirty | ImageFlagBits::Registered));
}
namespace {
struct XsWork {
    std::atomic<u64> all_us{},all_n{};
    std::atomic<u64> time_us{}, calls{};
    struct Measure {
        XsWork& work;
        std::chrono::steady_clock::time_point start=std::chrono::steady_clock::now();
        ~Measure() {
            auto elapsed=std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now()-start).count();
            work.time_us.fetch_add(elapsed,std::memory_order_relaxed);
            work.calls.fetch_add(1,std::memory_order_relaxed);
            work.all_n.fetch_add(1,std::memory_order_relaxed);
            work.all_us.fetch_add(elapsed,std::memory_order_relaxed);
        }
    };
};
XsWork xs_new_image, xs_refresh, xs_collect, xs_dispose;
// Scoped to a single image and render thread. Existing levels remain GPU-owned.
thread_local const Image* xs_append_image=nullptr;
thread_local u32 xs_append_level=0;

XsWork xs_expand, xs_get, xs_detile, xs_upload, xs_limit;
}


extern "C" void xs_paging223(uint64_t*);
extern "C" void xs_frame223(long long delta) {
    using namespace BbStats;
    auto dt=delta;
    Stream475::priorUs.store(delta>0 && delta<1000000 ? unsigned(delta) : 1000000u,std::memory_order_relaxed);
    uint64_t value[]={0,0,0,xs_new_image.all_n.load(),xs_new_image.all_us.load(),xs_refresh.all_us.load(),xs_detile.all_us.load(),xs_collect.all_us.load(),xs_dispose.all_us.load(),
         sync_recording_ns.load()/1000, host_copies_wait_ns.load()/1000,copy_threads_wait_ns.load()/1000,tick_wait_ns.load()/1000,gpu_idle_ns.load()/1000,
         draws.load(),protect_calls.load(),tracker_faults.load(),buffer_upload_bytes.load(),image_upload_bytes.load(),
         XsUpload402::joined.load(),XsUpload402::soft.load(),XsUpload402::submissions.load(),
         XsUpload402::submit_us.load(),XsUpload402::queue_us.load(),xs_limit.all_us.load()};
    xs_paging223(value);
    static uint64_t prev[sizeof(value)/sizeof(value[0])];
    const auto frame474=BbProcessMemory::TickMilliseconds();
    Route478::mark(Route478::Frame,(unsigned)frame474);
    XsSubmit474::events.frame(frame474,dt,value[21]-prev[21]);
    Frame476(frame474,dt,value[3]-prev[3]);
    if (dt>24000 || value[3]-prev[3]>48) {
       char buf[512];int n=std::snprintf(buf,sizeof(buf),"XsFrame tick=%llu dt=%lld",(unsigned long long)frame474,dt);
       const char* keys[]={"page","disk","pages","made","make","refresh","detile","gc","dispose","sync","host","copy","fence","idle","draws","protect","faults","buf","img","joined","soft","submits","submit_us","queue_us","limit_us"};
       static_assert(sizeof(keys)/sizeof(*keys)==sizeof(value)/sizeof(*value));
       for (size_t i=0;i<std::size(value)&&n>0&&n<450;++i) n+=std::snprintf(buf+n,sizeof(buf)-n," %s=%llu",keys[i],(unsigned long long)(value[i]-prev[i]));
       std::puts(buf);
    }
    std::memcpy(prev,value,sizeof(value));
}
bool BbCopyBits(Image& source, Image& target); // image.cpp, audit 2026-12-05
static thread_local ImageId bb_carry_from{};

extern thread_local bool bb_twin_allowed;
bool BbNeedsTwin(const Image& image, vk::Format view_format);

static constexpr u64 PageShift = 12;
static constexpr u64 NumFramesBeforeRemoval = 32;
// bbport (2026-10-28): reduced texture detail, for the log.
static u64 reduced_images = 0, reduced_bytes = 0, reduced_replaced = 0;

// Only the native objects move across threads. Scheduling, guest protection,
// texture-cache slots, aliasing and twin bookkeeping remain on their owner.
// 2026-12-26 (memory audit): nearly empty texture blocks. Compressed textures share memory blocks of 16 MiB, and one
// 64 KiB texture keeps a whole block: in one measured run 13 blocks held 21 MiB of textures, and in a longer play the
// part of the DirectX memory that is nobody's grew to about 400 MiB, at which the cache throws away textures by
// age, which frees textures but no blocks. The place of a small texture was also handed to the next one of its shape
// (Returned472), so such a block could stay for good. Now a texture in a nearly empty block gives its place back for real,
// and the last few of the emptiest block leave a few at a time: the next use makes them again from game memory, in a
// fuller block. texture-holes.txt in the user folder: 0 off, 1 on (default), 2 only measures.
extern "C" int xs_range_in_ram525(uintptr_t at, u64 size);
namespace Holes525 {
struct Block {
    u64 size{}, used{}, last{}, first{}, grown{};
    u32 count{}, stuck{}, back{};
};
std::unordered_map<VkDeviceMemory, Block> blocks;     // under the texture cache's lock
VkDeviceMemory target{};
u64 next{}, report{}, since{}, given_up{}, sent{}, moved{}, moved_bytes{}, emptied{}, paged{}, looks{}, look_us{}, kept_place{};
std::mutex lock;
std::vector<VkDeviceMemory> sparse;                    // under lock: Retire reads it from a deferred operation
int Mode() {
    static const int mode = [] {
        int m = 1;
        if (const char* root = std::getenv("BB_GPU_USER_DIR"); root && *root) {
            const auto path = std::string(root) + "\\texture-holes.txt";
            if (auto* f = std::fopen(path.c_str(), "rb")) {
                const int c = std::fgetc(f);
                std::fclose(f);
                if (c >= '0' && c <= '2') m = c - '0';
            }
        }
        std::printf("XsHoles525 mode=%d\n", m);
        return m;
    }();
    return mode;
}
bool Leaving(const UniqueImage& image) {
    if (Mode() != 1 || !image.allocation) return false;
    VmaAllocationInfo2 info{};
    vmaGetAllocationInfo2(image.allocator, image.allocation, &info);
    std::scoped_lock guard{lock};
    const bool leaves = std::ranges::find(sparse, info.allocationInfo.deviceMemory) != sparse.end();
    if (leaves) ++kept_place;
    return leaves;
}
} // namespace Holes525

namespace {
struct FinishedImages459 {
    struct Job {
        UniqueImage image;
        std::array<vk::UniqueImageView,16> views;
        u64 bytes{};
        Vulkan::Runtime* recycle{};
        void Release() {
            for (auto& v:views) v.reset();
            if(recycle && !bb_gc_objects_high.load(std::memory_order_relaxed)) {
                const auto m=BbProcessMemory::Get();
                if(m.app_info_valid && Offer472(*recycle,image,m.available_commit))return;
            }
            image.Destroy();
        }
    };
    std::mutex lock;
    std::condition_variable signal;
    std::thread worker;
    Vulkan::Runtime* owner{};
    bool stop{};
    std::array<std::unique_ptr<Job>,32> jobs;
    unsigned head{},queued{},high{};
    unsigned spareJobs{};
    std::chrono::steady_clock::time_point deadline{};
    void Fill(Vulkan::Runtime& rt) {
        std::unique_lock guard{lock,std::try_to_lock};
        if(!guard || owner!=&rt || stop || spareJobs)return;
        // One short slice per frame. Release jobs always win. Never build up
        // extra work after a long frame or make the submitter wait for room.
        deadline=std::chrono::steady_clock::now()+std::chrono::microseconds(1500);
        spareJobs=6;
        guard.unlock();
        signal.notify_one();
    }
    u64 bytes{},accepted{},released{},full{},cost{},slowest{},peak{};
    void Run(){
        std::unique_lock guard{lock};
        for(;;){
            signal.wait(guard,[&]{return stop || queued || spareJobs;});
            if(!queued && stop){spareJobs=0;return;}
            if(!queued) {
                if(std::chrono::steady_clock::now()>=deadline){spareJobs=0;continue;}
                auto* rt=owner;
                const auto until=deadline;
                --spareJobs;
                guard.unlock();
                const auto m=BbProcessMemory::Get();
                const bool more=Prepare476(*rt,m.available_commit,m.app_info_valid);
                guard.lock();
                if(!more && until==deadline)spareJobs=0;
                continue;
            }
            auto job=std::move(jobs[head]);
            head=(head+1)%jobs.size();
            --queued;
            guard.unlock();
            auto begin=std::chrono::steady_clock::now();
            job->Release();
            const u64 elapsed=std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now()-begin).count();
            guard.lock();
            ++released;bytes-=job->bytes;cost+=elapsed;slowest=std::max(slowest,elapsed);
            if(released<=2 || released%256==0)
                std::printf("XsFree459 tick=%llu accepted=%llu released=%llu full=%llu high=%u peakKiB=%llu us=%llu max=%llu\n",
                  (unsigned long long)BbProcessMemory::TickMilliseconds(),
                  (unsigned long long)accepted,(unsigned long long)released,(unsigned long long)full,
                  high,(unsigned long long)(peak>>10),(unsigned long long)cost,(unsigned long long)slowest);
        }
    }
    void Start(Vulkan::Runtime& rt){
        if(EmulatorSettingsImpl::Flag("BB_DISABLE_FREE459",false))return;
        std::scoped_lock guard{lock};
        if(owner)return;
        stop=false;
        owner=&rt;
        worker=std::thread([this]{Run();});
    }
    void Drain(Vulkan::Runtime& rt){
        {
            std::scoped_lock guard{lock};
            if(owner!=&rt)return;
            stop=true;
        }
        signal.notify_one();
        worker.join();
        std::scoped_lock guard{lock};
        ASSERT(!bytes && !queued && accepted==released);
        owner=nullptr;
    }
    void Retire(Vulkan::Runtime& rt, Image& source, Common::SlotVector<ImageView>& slots){
        if(!source.backing || source.backing_images.size()!=1 ||
           bb_gc_objects_high.load(std::memory_order_relaxed))return;
        auto& b=source.backing_images.front();
        const u64 amount=b.image.size_bytes;
        if(!b.image || !b.image.allocation || !amount || amount>2_MB || b.image_view_ids.size()>16)return;
        const auto mem=BbProcessMemory::Get();
        if(mem.app_info_valid && mem.available_commit<256_MB)return;
        const u64 budget=mem.app_info_valid && mem.available_commit<384_MB ? 3_MB : 8_MB;
        auto item=std::make_unique<Job>();
        std::unique_lock guard{lock};
        if(owner!=&rt || stop)return;
        if(queued>=jobs.size() || bytes+amount>budget){++full;return;}
        size_t i=0;
        for(const auto id:b.image_view_ids)item->views[i++]=std::move(slots[id].image_view);
        if(!Holes525::Leaving(b.image) && Eligible472(source) && XsPressure473::policy(mem.available_commit,mem.app_info_valid,
                                                       XsPressure473::enabled()).target)
            item->recycle=&rt;
        item->image=std::move(b.image);
        item->image.size_bytes=amount;
        item->bytes=amount;
        bytes+=amount;peak=std::max(peak,bytes);
        jobs[(head+queued)%jobs.size()]=std::move(item);
        ++queued;++accepted;high=std::max(high,queued);
        guard.unlock();
        signal.notify_one();
    }
};
FinishedImages459& Finished459(){
    static FinishedImages459 queue;
    return queue;
}
}

TextureCache::TextureCache(const Vulkan::Instance& instance_, Vulkan::Scheduler& scheduler_,
                           Vulkan::Runtime& runtime_, AmdGpu::Liverpool* liverpool_,
                           BufferCache& buffer_cache_, PageManager& tracker_)
    : instance{instance_}, scheduler{scheduler_}, runtime{runtime_}, liverpool{liverpool_},
      buffer_cache{buffer_cache_}, tracker{tracker_}, blit_helper{instance, scheduler},
      tile_manager{instance, scheduler, runtime, buffer_cache.GetStreamBuffer()},
      readback_linear_images{EmulatorSettings.IsReadbackLinearImagesEnabled()} {

    Finished459().Start(runtime);
    u32 max_samplers = instance.GetMaxSamplerAllocationCount();
    trigger_gc_samplers = max_samplers * 3 / 4;
    pressure_gc_samplers = max_samplers * 7 / 8;
    critical_gc_samplers = max_samplers * 15 / 16;

    // Set up garbage collection parameters.
    if (!instance.CanReportMemoryUsage()) {
        trigger_gc_memory = 0;
        pressure_gc_memory = DEFAULT_PRESSURE_GC_MEMORY;
        critical_gc_memory = DEFAULT_CRITICAL_GC_MEMORY;
        return;
    }

    const s64 device_local_memory = static_cast<s64>(instance.GetTotalMemoryBudget());
    const s64 min_spacing_expected = device_local_memory - 1_GB;
    const s64 min_spacing_critical = device_local_memory - 512_MB;
    const s64 mem_threshold = std::min<s64>(device_local_memory, TARGET_GC_THRESHOLD);
    const s64 min_vacancy_expected = (6 * mem_threshold) / 10;
    const s64 min_vacancy_critical = (2 * mem_threshold) / 10;
    pressure_gc_memory = static_cast<u64>(
        std::max<u64>(std::min(device_local_memory - min_vacancy_expected, min_spacing_expected),
                      DEFAULT_PRESSURE_GC_MEMORY));
    critical_gc_memory = static_cast<u64>(
        std::max<u64>(std::min(device_local_memory - min_vacancy_critical, min_spacing_critical),
                      DEFAULT_CRITICAL_GC_MEMORY));
    trigger_gc_memory = static_cast<u64>((device_local_memory - mem_threshold) / 2);
}

void XsRefill(const Vulkan::Instance&, Vulkan::Runtime&, Common::SlotVector<ImageView>&);
void XsDropStock(Vulkan::Runtime&);
TextureCache::~TextureCache() { Finished459().Drain(runtime); XsDropStock(runtime); }

void TextureCache::ProcessDownloadImages() {
    std::unique_lock lk{download_images_mutex};
    for (const ImageId image_id : download_images) {
        DownloadImageMemory(image_id, true);
    }
    download_images.clear();
}

void TextureCache::DownloadImageMemory(ImageId image_id, bool sync) {
    Image& image = slot_images[image_id];
    if (False(image.flags & ImageFlagBits::GpuModified) || image.usage.host_skip) {
        return;
    }
    const u32 download_size = image.info.pitch * image.info.size.height * image.info.size.depth *
                              image.info.resources.layers * (image.info.num_bits / 8);
    ASSERT(download_size <= image.info.guest_size);
    const auto download =
        runtime.GetStagingPool().Request(download_size, MemoryType::HostCached, 16, !sync);
    const vk::BufferImageCopy image_download = {
        .bufferOffset = download.offset,
        .bufferRowLength = image.info.pitch,
        .bufferImageHeight = image.info.size.height,
        .imageSubresource =
            {
                .aspectMask = image.info.props.is_depth ? vk::ImageAspectFlagBits::eDepth
                                                        : vk::ImageAspectFlagBits::eColor,
                .mipLevel = 0,
                .baseArrayLayer = 0,
                .layerCount = image.info.resources.layers,
            },
        .imageOffset = {0, 0, 0},
        .imageExtent = {image.info.size.width, image.info.size.height, image.info.size.depth},
    };
    runtime.DownloadImage(&image, download.buffer, std::span{&image_download, 1});
    if (sync) {
        scheduler.Finish();
        download.Invalidate();
        Core::Memory::Instance()->TryWriteBacking(std::bit_cast<u8*>(image.info.guest_address),
                                                  download.mapped, download_size);
    } else {
        scheduler.DeferPriorityOperation(
            [this, device_addr = image.info.guest_address, download, download_size] {
                download.Invalidate();
                Core::Memory::Instance()->TryWriteBacking(std::bit_cast<u8*>(device_addr),
                                                          download.mapped, download_size);
                runtime.GetStagingPool().FreeDeferred(download);
            });
    }
}

/// bbport: the guest memory a MaybeCpuDirty check compares, the same at marking and at
/// refresh (they hashed different ranges, the whole image and its first 8x8 pixels, so the
/// first check never matched). Such an image lies within the faulting page: cheap to hash
/// whole, and a CPU write past its first pixels still counts.
u64 TextureCache::MaybeDirtyHash(const Image& image) {
    return XXH3_64bits(std::bit_cast<const u8*>(image.info.guest_address), image.info.guest_size);
}

void TextureCache::MarkAsMaybeDirty(ImageId image_id, Image& image) {
    if (image.hash == 0) {
        // Initialize hash
        image.hash = MaybeDirtyHash(image);
    }
    image.flags |= ImageFlagBits::MaybeCpuDirty;
    UntrackImage(image_id);
}

void TextureCache::InvalidateMemory(VAddr addr, size_t size) {
    std::scoped_lock lock{mutex};
    const auto pages_start = PageManager::GetPageAddr(addr);
    const auto pages_end = PageManager::GetNextPageAddr(addr + size - 1);
    ForEachImageInRegion(pages_start, pages_end - pages_start, [&](ImageId image_id, Image& image) {
        const auto image_begin = image.info.guest_address;
        const auto image_end = image.info.guest_address + image.info.guest_size;
        if (image.Overlaps(addr, size)) {
            // Modified region overlaps image, so the image was definitely accessed by this fault.
            // Untrack the image, so that the range is unprotected and the guest can write freely.
            image.flags |= ImageFlagBits::CpuDirty;
            UntrackImage(image_id);
        } else if (pages_end < image_end) {
            // This page access may or may not modify the image.
            // We should not mark it as dirty now. If it really was modified
            // it will receive more invalidations on its other pages.
            // Remove tracking from this page only.
            UntrackImageHead(image_id);
        } else if (image_begin < pages_start) {
            // This page access does not modify the image but the page should be untracked.
            // We should not mark this image as dirty now. If it really was modified
            // it will receive more invalidations on its other pages.
            UntrackImageTail(image_id);
        } else {
            // Image begins and ends on this page so it can not receive any more invalidations.
            // We will check it's hash later to see if it really was modified.
            MarkAsMaybeDirty(image_id, image);
        }
    });
}

void TextureCache::InvalidateMemoryFromGPU(VAddr address, size_t max_size) {
    std::scoped_lock lock{mutex};
    ForEachImageInRegion(address, max_size, [&](ImageId image_id, Image& image) {
        // Only consider images that match base address.
        // TODO: Maybe also consider subresources
        if (image.info.guest_address != address) {
            return;
        }
        // Ensure image is reuploaded when accessed again.
        image.flags |= ImageFlagBits::GpuDirty;
    });
}

void TextureCache::UnmapMemory(VAddr cpu_addr, size_t size) {
    std::scoped_lock lk{mutex};

    ImageIds deleted_images;
    ForEachImageInRegion(cpu_addr, size, [&](ImageId id, Image&) { deleted_images.push_back(id); });
    for (const ImageId id : deleted_images) {
        // TODO: Download image data back to host.
        FreeImage(id);
    }
}

ImageId TextureCache::ResolveDepthOverlap(const ImageInfo& requested_info, BindingType binding,
                                          ImageId cache_image_id) {
    auto& cache_image = slot_images[cache_image_id];

    if (!cache_image.info.props.is_depth && !requested_info.props.is_depth) {
        return {};
    }

    const bool stencil_match =
        requested_info.props.has_stencil == cache_image.info.props.has_stencil;
    const bool bpp_match = requested_info.num_bits == cache_image.info.num_bits;

    // If an image in the cache has less slices we need to expand it
    bool recreate = cache_image.info.resources < requested_info.resources;

    switch (binding) {
    case BindingType::Texture:
        // The guest requires a depth sampled texture, but cache can offer only Rxf. Need to
        // recreate the image.
        recreate |= requested_info.props.is_depth && !cache_image.info.props.is_depth;
        break;
    case BindingType::Storage:
        // If the guest is going to use previously created depth as storage, the image needs to be
        // recreated. (TODO: Probably a case with linear rgba8 aliasing is legit)
        recreate |= cache_image.info.props.is_depth;
        break;
    case BindingType::RenderTarget:
        // Render target can have only Rxf format. If the cache contains only Dx[S8] we need to
        // re-create the image.
        ASSERT(!requested_info.props.is_depth);
        recreate |= cache_image.info.props.is_depth;
        break;
    case BindingType::DepthTarget:
        // The guest has requested previously allocated texture to be bound as a depth target.
        // In this case we need to convert Rx float to a Dx[S8] as requested
        recreate |= !cache_image.info.props.is_depth;

        // The guest is trying to bind a depth target and cache has it. Need to be sure that aspects
        // and bpp match
        recreate |= cache_image.info.props.is_depth && !(stencil_match && bpp_match);
        break;
    default:
        break;
    }

    if (recreate) {
        auto new_info = requested_info;
        new_info.resources = std::max(requested_info.resources, cache_image.info.resources);
        new_info.UpdateSize();
        const auto new_image_id = slot_images.insert(instance, runtime, slot_image_views, new_info);
        RegisterImage(new_image_id);

        // insert() may have grown slot_images and moved every image: `cache_image` would then
        // point at freed storage, so look it up again.
        auto& old_image = slot_images[cache_image_id];

        // Inherit image usage
        auto& new_image = slot_images[new_image_id];
        new_image.usage = old_image.usage;
        new_image.flags &= ~ImageFlagBits::Dirty;
        // When creating a depth buffer through overlap resolution don't clear it on first use.
        new_image.info.meta_info.htile_clear_mask = 0;
        runtime.CopyColorAndDepth(&old_image, &new_image);

        // Free the cache image.
        FreeImage(cache_image_id);
        return new_image_id;
    }

    // Will be handled by view
    return cache_image_id;
}

std::tuple<ImageId, int, int> TextureCache::ResolveOverlap(const ImageInfo& image_info,
                                                           BindingType binding,
                                                           ImageId cache_image_id,
                                                           ImageId merged_image_id) {
    auto& cache_image = slot_images[cache_image_id];
    const bool safe_to_delete =
        scheduler.CurrentTick() - cache_image.tick_accessed_last > NumFramesBeforeRemoval;

    // Equal address
    if (image_info.guest_address == cache_image.info.guest_address) {
        const u32 lhs_block_size = image_info.num_bits * image_info.num_samples;
        const u32 rhs_block_size = cache_image.info.num_bits * cache_image.info.num_samples;
        if (image_info.BlockDim() != cache_image.info.BlockDim() ||
            lhs_block_size != rhs_block_size) {
            // Very likely this kind of overlap is caused by allocation from a pool.
            if (safe_to_delete) {
                FreeImage(cache_image_id);
            }
            return {merged_image_id, -1, -1};
        }

        // XStation 2026-11-21 (twin.py): a render target / storage image in another D3D12 cast family than the
        // cached one at this address: a new image of its own format (the old one goes when it is idle).
        if ((binding == BindingType::RenderTarget || binding == BindingType::Storage) &&
            BbNeedsTwin(cache_image, image_info.pixel_format)) {
            static std::atomic<int> noted{0};
            if (noted.fetch_add(1) < 16) {
                std::printf("Image twin: %s %s target at %#llx gets its own image (cached one is %s)\n",
                            vk::to_string(image_info.pixel_format).c_str(),
                            binding == BindingType::Storage ? "storage" : "render",
                            (unsigned long long)image_info.guest_address,
                            vk::to_string(cache_image.info.pixel_format).c_str());
                std::fflush(stdout);
            }
            // audit 2026-12-05 (audit_carry.py): the new image starts with what the GPU wrote into this one
            if (True(cache_image.flags & ImageFlagBits::GpuModified) &&
                False(cache_image.flags & ImageFlagBits::Dirty)) {
                bb_carry_from = cache_image_id;
            }
            if (safe_to_delete) {
                FreeImage(cache_image_id);
            }
            return {merged_image_id, -1, -1};
        }
        if (const auto depth_image_id = ResolveDepthOverlap(image_info, binding, cache_image_id)) {
            return {depth_image_id, -1, -1};
        }

        // Compressed view of uncompressed image with same block size.
        if (image_info.props.is_block && !cache_image.info.props.is_block) {
            return {ExpandImage(image_info, cache_image_id), -1, -1};
        }

        if (image_info.guest_size == cache_image.info.guest_size &&
            (image_info.type == AmdGpu::ImageType::Color3D ||
             cache_image.info.type == AmdGpu::ImageType::Color3D)) {
            return {ExpandImage(image_info, cache_image_id), -1, -1};
        }

        const bool pow2_padding_only =
            image_info.props.is_pow2 != cache_image.info.props.is_pow2 &&
            image_info.tile_mode == cache_image.info.tile_mode &&
            image_info.size == cache_image.info.size &&
            image_info.pitch == cache_image.info.pitch && image_info.resources.levels == 1 &&
            cache_image.info.resources.levels == 1 && image_info.resources.layers == 1 &&
            cache_image.info.resources.layers == 1;

        // Size and resources are less than or equal, use image view.
        if (image_info.pixel_format != cache_image.info.pixel_format ||
            image_info.guest_size <= cache_image.info.guest_size || pow2_padding_only) {
            auto result_id = merged_image_id ? merged_image_id : cache_image_id;
            const auto& result_image = slot_images[result_id];
            const bool is_compatible =
                IsVulkanFormatCompatible(result_image.info.pixel_format, image_info.pixel_format);
            return {is_compatible ? result_id : ImageId{}, -1, -1};
        }

        // Size and resources are greater, expand the image.
        if (image_info.type == cache_image.info.type &&
            image_info.resources > cache_image.info.resources) {
            return {ExpandImage(image_info, cache_image_id), -1, -1};
        }

        // Size is greater but resources are not, because the tiling mode is different.
        // Likely the address is reused for a image with a different tiling mode.
        if (image_info.tile_mode != cache_image.info.tile_mode) {
            if (safe_to_delete) {
                FreeImage(cache_image_id);
            }
            return {merged_image_id, -1, -1};
        }

        // Enhanced debug logging for unreachable case
        // Calculate expected size based on format and dimensions
        u64 expected_size =
            (static_cast<u64>(image_info.size.width) * static_cast<u64>(image_info.size.height) *
             static_cast<u64>(image_info.size.depth) * static_cast<u64>(image_info.num_bits) / 8);
        LOG_ERROR(Render_Vulkan,
                  "Unresolvable image overlap with equal memory address:\n"
                  "=== OLD IMAGE (cached) ===\n"
                  "  Address:        {:#x}\n"
                  "  Size:           {:#x} bytes\n"
                  "  Format:         {}\n"
                  "  Type:           {}\n"
                  "  Width:          {}\n"
                  "  Height:         {}\n"
                  "  Depth:          {}\n"
                  "  Pitch:          {}\n"
                  "  Mip levels:     {}\n"
                  "  Array layers:   {}\n"
                  "  Samples:        {}\n"
                  "  Tile mode:      {:#x}\n"
                  "  Block size:     {} bits\n"
                  "  Is block-comp:  {}\n"
                  "  Guest size:     {:#x}\n"
                  "  Last accessed:  tick {}\n"
                  "  Safe to delete: {}\n"
                  "  isPow2:         {}\n"
                  "  Alt tile:       {}\n"
                  "\n"
                  "=== NEW IMAGE (requested) ===\n"
                  "  Address:        {:#x}\n"
                  "  Size:           {:#x} bytes\n"
                  "  Format:         {}\n"
                  "  Type:           {}\n"
                  "  Width:          {}\n"
                  "  Height:         {}\n"
                  "  Depth:          {}\n"
                  "  Pitch:          {}\n"
                  "  Mip levels:     {}\n"
                  "  Array layers:   {}\n"
                  "  Samples:        {}\n"
                  "  Tile mode:      {:#x}\n"
                  "  Block size:     {} bits\n"
                  "  Is block-comp:  {}\n"
                  "  Guest size:     {:#x}\n"
                  "  isPow2:         {}\n"
                  "  Alt tile:       {}\n"
                  "\n"
                  "=== COMPARISON ===\n"
                  "  Same format:           {}\n"
                  "  Same type:             {}\n"
                  "  Same tile mode:        {}\n"
                  "  Same block size:       {}\n"
                  "  Same BlockDim:         {}\n"
                  "  Same pitch:            {}\n"
                  "  Same pow2:             {}\n"
                  "  Same alt tile:         {}\n"
                  "  Old resources <= new:  {} (old: {}, new: {})\n"
                  "  Old size <= new size:  {}\n"
                  "  Expected size (calc):  {} bytes\n"
                  "  Size ratio (new/expected): {:.2f}x\n"
                  "  Size ratio (new/old):  {:.2f}x\n"
                  "  Old vs expected diff:  {} bytes ({:+.2f}%)\n"
                  "  New vs expected diff:  {} bytes ({:+.2f}%)\n"
                  "  Merged image ID:       {}\n"
                  "  Binding type:          {}\n"
                  "  Current tick:          {}\n"
                  "  Age (ticks since last access): {}",

                  // Old image details
                  cache_image.info.guest_address, cache_image.info.guest_size,
                  vk::to_string(cache_image.info.pixel_format),
                  static_cast<int>(cache_image.info.type), cache_image.info.size.width,
                  cache_image.info.size.height, cache_image.info.size.depth, cache_image.info.pitch,
                  cache_image.info.resources.levels, cache_image.info.resources.layers,
                  cache_image.info.num_samples, static_cast<u32>(cache_image.info.tile_mode),
                  cache_image.info.num_bits, +cache_image.info.props.is_block,
                  cache_image.info.guest_size, cache_image.tick_accessed_last, safe_to_delete,
                  bool(cache_image.info.props.is_pow2), cache_image.info.alt_tile,

                  // New image details
                  image_info.guest_address, image_info.guest_size,
                  vk::to_string(image_info.pixel_format), static_cast<int>(image_info.type),
                  image_info.size.width, image_info.size.height, image_info.size.depth,
                  image_info.pitch, image_info.resources.levels, image_info.resources.layers,
                  image_info.num_samples, static_cast<u32>(image_info.tile_mode),
                  image_info.num_bits, image_info.props.is_block, image_info.guest_size,
                  bool(image_info.props.is_pow2), image_info.alt_tile,

                  // Comparison
                  (image_info.pixel_format == cache_image.info.pixel_format),
                  (image_info.type == cache_image.info.type),
                  (image_info.tile_mode == cache_image.info.tile_mode),
                  (image_info.num_bits == cache_image.info.num_bits),
                  (image_info.BlockDim() == cache_image.info.BlockDim()),
                  (image_info.pitch == cache_image.info.pitch),
                  (image_info.props.is_pow2 == cache_image.info.props.is_pow2),
                  (image_info.alt_tile == cache_image.info.alt_tile),
                  (cache_image.info.resources <= image_info.resources),
                  cache_image.info.resources.levels, image_info.resources.levels,
                  (cache_image.info.guest_size <= image_info.guest_size), expected_size,

                  // Size ratios
                  static_cast<double>(image_info.guest_size) / expected_size,
                  static_cast<double>(image_info.guest_size) / cache_image.info.guest_size,

                  // Difference between actual and expected sizes with percentages
                  static_cast<s64>(cache_image.info.guest_size) - static_cast<s64>(expected_size),
                  (static_cast<double>(cache_image.info.guest_size) / expected_size - 1.0) * 100.0,

                  static_cast<s64>(image_info.guest_size) - static_cast<s64>(expected_size),
                  (static_cast<double>(image_info.guest_size) / expected_size - 1.0) * 100.0,

                  merged_image_id.index, static_cast<int>(binding), scheduler.CurrentTick(),
                  scheduler.CurrentTick() - cache_image.tick_accessed_last);

        UNREACHABLE_MSG("Encountered unresolvable image overlap with equal memory address.");
    }

    // Right overlap, the image requested is a possible subresource of the image from cache.
    if (image_info.guest_address > cache_image.info.guest_address) {
        if (auto mip = image_info.MipOf(cache_image.info); mip >= 0) {
            if (auto slice = image_info.SliceOf(cache_image.info, mip); slice >= 0) {
                return {cache_image_id, mip, slice};
            }
        }

        // Image isn't a subresource but a chance overlap.
        if (safe_to_delete) {
            FreeImage(cache_image_id);
        }

        return {{}, -1, -1};
    } else {
        // Left overlap, the image from cache is a possible subresource of the image requested
        if (auto mip = cache_image.info.MipOf(image_info); mip >= 0) {
            if (auto slice = cache_image.info.SliceOf(image_info, mip); slice >= 0) {
                // We have a larger image created and a separate one, representing a subres of it
                // bound as render target. In this case we need to rebind render target.
                if (cache_image.binding.is_target) {
                    cache_image.binding.needs_rebind = 1u;
                    if (merged_image_id) {
                        GetImage(merged_image_id).binding.is_target = 1u;
                    }

                    FreeImage(cache_image_id);
                    return {merged_image_id, -1, -1};
                }

                // We need to have a larger, already allocated image to copy this one into
                if (merged_image_id) {
                    auto& merged_image = slot_images[merged_image_id];
                    // bbport (2026-10-28): a reduced texture's data is in guest memory; a
                    // reduced merged image uploads it again from there.
                    if (cache_image.usage.host_skip || merged_image.usage.host_skip) {
                        merged_image.flags |= ImageFlagBits::Dirty;
                    } else {
                        runtime.CopyMip(&cache_image, &merged_image, mip, slice);
                    }
                    FreeImage(cache_image_id);
                }
            }
        }
    }

    return {merged_image_id, -1, -1};
}

ImageId TextureCache::ExpandImage(const ImageInfo& info, ImageId image_id) {
    XsWork::Measure sampling{xs_expand};
    auto& existing=slot_images[image_id];
    const auto& old=existing.info;
    const u32 count=old.resources.levels;
    const auto fmt=info.pixel_format;
    const bool rgba=fmt==vk::Format::eR8G8B8A8Unorm || fmt==vk::Format::eR8G8B8A8Uint;
    bool append=rgba && count>0 && count+1==info.resources.levels &&
        info.guest_address && old.guest_address==info.guest_address &&
        old.guest_size<=info.guest_size && old.pixel_format==fmt &&
        old.size==info.size && old.type==info.type && info.type==AmdGpu::ImageType::Color2D &&
        info.size.width==info.size.height && info.size.width<=1024 && info.size.width>=32 &&
        info.size.depth==1 && old.tile_mode==info.tile_mode && old.pitch==info.pitch &&
        old.resources.layers==1 && info.resources.layers==1 && old.num_samples==1 && info.num_samples==1 &&
        existing.backing && existing.backing_images.size()==1 && existing.backing->num_samples==1 &&
        !existing.scene_proxy && !existing.usage.host_skip && !existing.usage.depth_target &&
        !existing.binding.is_bound && !existing.binding.is_target && !xs_append_image &&
        True(existing.flags & ImageFlagBits::GpuModified) && False(existing.flags & ImageFlagBits::Dirty);
    for (u32 m=0;append && m<count;++m) {
        const auto [a,b,c,d]=old.mips_layout[m];
        const auto [e,f,g,h]=info.mips_layout[m];
        append=a==e && b==f && c==g && d==h;
    }
    auto alloc=info;
    if (append) {
        const u32 capacity=existing.backing->image.image_ci.mipLevels;
        if (capacity>=info.resources.levels && existing.mip_hashes.size()>=info.resources.levels) {
            // Change only guest coverage. The native handle and previously
            // recorded views remain valid. No CPU read of earlier GPU mips.
            UnregisterImage(image_id);
            existing.info=info;
            existing.guest_end=info.guest_address+info.guest_size;
            RegisterImage(image_id);
            existing.flags |= ImageFlagBits::CpuDirty;
            {
                xs_append_image=&existing;
                xs_append_level=count;
                SCOPE_EXIT { xs_append_image=nullptr; xs_append_level=0; };
                RefreshImage(existing);
            }
            TrackImage(image_id);
            static thread_local u64 avoided=0;
            if (++avoided<=2 || (avoided%32)==0)
                std::printf("XsMip tick=%llu reused=%llu levels=%u capacity=%u\n",
                    (unsigned long long)BbProcessMemory::TickMilliseconds(),(unsigned long long)avoided,
                    count+1,capacity);
            return image_id;
        }
        // Reserve only after proven growth. Keep the normal first copy.
        u32 levels=1;
        for (u32 n=info.size.width;n>1;n>>=1) ++levels;
        if (levels>info.resources.levels) alloc.resources.levels=levels;
    }
    const auto new_image_id=slot_images.insert(instance,runtime,slot_image_views,alloc);
    slot_images[new_image_id].info=info;
    RegisterImage(new_image_id);

    auto& src_image = slot_images[image_id];
    auto& new_image = slot_images[new_image_id];

    RefreshImage(new_image);
    // bbport (2026-10-28): a reduced texture is never GPU-written; the refresh above has its data.
    if (!src_image.usage.host_skip) {
        runtime.CopyImage(&src_image, &new_image);
    }

    if (src_image.binding.is_bound || src_image.binding.is_target) {
        src_image.binding.needs_rebind = 1u;
    }

    FreeImage(image_id);
    TrackImage(new_image_id);
    return new_image_id;
}

// bbport (2026-10-28): reduced texture detail (the Kyty Xbox build's texture_mip_skip). How many
// finest mip levels the Vulkan image of a new texture leaves out: sampled, block-compressed 2D,
// 2D array and cube textures with a mip chain, from BB_TEXTURE_MIP_SKIP_MIN texels (default 256). Block-compressed
// images are never render targets or storage images. BB_TEXTURE_MIP_SKIP: levels (default 1, 0
// off, at most 2).
static u32 HostMipSkip(const ImageInfo& info, TextureCache::BindingType type) {
    static const u32 skip = [] {
        const char* env = std::getenv("BB_TEXTURE_MIP_SKIP");
        const u32 value = env && env[0] ? std::min<u32>(std::strtoul(env, nullptr, 10), 2) : 1;
        std::printf("TextureMips: %u finest level(s) of compressed textures left out\n", value);
        return value;
    }();
    static const u32 min_size = [] {
        const char* env = std::getenv("BB_TEXTURE_MIP_SKIP_MIN");
        return env && env[0] ? u32(std::strtoul(env, nullptr, 10)) : 256u;
    }();
    if (skip == 0 || type != TextureCache::BindingType::Texture || !info.props.is_block ||
        info.props.is_depth || info.props.is_volume || info.num_samples != 1 ||
        (info.type != AmdGpu::ImageType::Color2D && info.type != AmdGpu::ImageType::Color2DArray &&
         info.type != AmdGpu::ImageType::Cube) ||
        info.resources.levels < skip + 3 ||
        std::max(info.size.width, info.size.height) < min_size) {
        return 0;
    }
    // Levels stay whole 4x4 blocks.
    if (((info.size.width >> skip) & 3) != 0 || ((info.size.height >> skip) & 3) != 0) {
        return 0;
    }
    return skip;
}

ImageId TextureCache::FindImage(ImageDesc& desc, bool exact_fmt) {
    const auto& info = desc.info;
    ASSERT(info.guest_address != 0);

    std::scoped_lock lock{mutex};

    u64 key_hash = info.guest_address ^ info.guest_size << 17 ^ u64(info.pixel_format) << 40 ^
                   u64(info.size.width) << 24 ^ info.size.height ^ u64(desc.type) << 58 ^
                   u64(exact_fmt) << 63;
    key_hash = (key_hash ^ key_hash >> 33) * 0xFF51AFD7ED558CCDull;
    key_hash = (key_hash ^ key_hash >> 33) * 0xC4CEB9FE1A85EC53ull;
    key_hash ^= key_hash >> 33;
    auto& cached = find_image_cache[key_hash % find_image_cache.size()];
    // Different allocations may reuse the same guest address after a map
    // change. A sampled color resource still needs a color image; neither
    // equal bytes per texel nor a depth attachment at that address suffices.
    const auto compatible_sample=[&](const Image& image) {
        if(desc.type!=BindingType::Texture)return true;
        if(image.info.props.is_depth) {
            return XsAlias::CanSampleDepth(image.info.pixel_format,desc.view_info.format,
                                           image.info.props.has_stencil);
        }
        // A synthetic stencil association is not a general color texture.
        return !image.depth_id || image.info.pixel_format!=vk::Format::eUndefined ||
               XsAlias::Stencil(desc.view_info.format,desc.view_info.is_storage);
    };
    // An exact match stays valid while that image is registered with the same description;
    // resolved overlaps (views into other images) only until any image registration changes.
    const auto still_exact = [&] {
        if (cached.view_mip >= 0 || cached.view_slice >= 0 || !cached.image_id ||
            !slot_images.is_allocated(cached.image_id)) {
            return false;
        }
        const Image& image = slot_images[cached.image_id];
        return True(image.flags & ImageFlagBits::Registered) &&
               image.info.guest_address == info.guest_address &&
               image.info.guest_size == info.guest_size && image.info.size == info.size &&
               image.info.pixel_format == info.pixel_format;
    };
    if ((cached.generation == registry_generation.load(std::memory_order_relaxed) || still_exact()) &&
        cached.address == info.guest_address &&
        cached.size == info.guest_size && cached.extent == info.size &&
        cached.format == info.pixel_format && cached.type == info.type &&
        cached.exact_fmt == exact_fmt && cached.binding == desc.type &&
        cached.levels == info.resources.levels && cached.layers == info.resources.layers &&
        !BbToggle::Disabled(BbToggle::FindImageCache) && cached.image_id &&
        slot_images.is_allocated(cached.image_id) && compatible_sample(slot_images[cached.image_id])) {
        Image& image = slot_images[cached.image_id];
        image.tick_accessed_last = scheduler.CurrentTick();
        TouchImage(image);
        if (cached.view_mip > 0) {
            desc.view_info.range.base.level = cached.view_mip;
        }
        if (cached.view_slice > 0) {
            desc.view_info.range.base.layer = cached.view_slice;
        }
        return cached.image_id;
    }

    ImageIds image_ids;
    bb_carry_from = {}; // audit 2026-12-05
    ForEachImageInRegion(info.guest_address, info.guest_size,
                         [&](ImageId image_id, Image& image) {
                             if (compatible_sample(image)) {
                                 image_ids.push_back(image_id);
                             } else if(image.info.guest_address==info.guest_address) {
                                 XsAlias::Note("selection",info.guest_address,image.info.pixel_format,
                                               desc.view_info.format,image.info.size.width,image.info.size.height);
                             }
                         });

    ImageId image_id{};

    // Check for a perfect match first
    for (const auto& cache_id : image_ids) {
        auto& cache_image = slot_images[cache_id];
        if (cache_image.info.guest_address != info.guest_address) {
            continue;
        }
        if (cache_image.info.guest_size != info.guest_size) {
            continue;
        }
        if (cache_image.info.size != info.size) {
            continue;
        }
        if (!IsVulkanFormatCompatible(cache_image.info.pixel_format, info.pixel_format) ||
            (cache_image.info.type != info.type && info.size != Extent3D{1, 1, 1})) {
            continue;
        }
        if (exact_fmt && info.pixel_format != cache_image.info.pixel_format) {
            continue;
        }
        // XStation 2026-11-21 (twin.py): a write in another D3D12 cast family needs its own image.
        if ((desc.type == BindingType::RenderTarget || desc.type == BindingType::Storage) &&
            BbNeedsTwin(cache_image, info.pixel_format)) {
            continue;
        }
        // Whole-range aliases can survive a world reload. E.g. half-size
        // depth (R32F) and SSAO or velocity (RGBA8) reuse identical tiled
        // guest memory, but have distinct D3D12 resources. A later candidate
        // from the other cast family would make the shader copy stale bits.
        // Keep exact typed render targets ahead of those alternatives. Preserve
        // real format reinterpretation when there is no exact target.
        if (desc.type == BindingType::Texture && image_id &&
            cache_image.info.pixel_format != info.pixel_format &&
            info.pixel_format == desc.view_info.format &&
            slot_images[image_id].info.pixel_format == info.pixel_format &&
            slot_images[image_id].usage.render_target &&
            BbNeedsTwin(cache_image, info.pixel_format)) {
            continue;
        }
        image_id = cache_id;
    }

    // Try to resolve overlaps (if any)
    int view_mip{-1};
    int view_slice{-1};
    if (!image_id) {
        for (const auto& cache_id : image_ids) {
            view_mip = -1;
            view_slice = -1;

            const auto& merged_info = image_id ? slot_images[image_id].info : info;
            auto [overlap_image_id, overlap_view_mip, overlap_view_slice] =
                ResolveOverlap(merged_info, desc.type, cache_id, image_id);
            if (overlap_image_id) {
                image_id = overlap_image_id;
                view_mip = overlap_view_mip;
                view_slice = overlap_view_slice;
            }
        }
    }

    if (image_id) {
        Image& image_resolved = slot_images[image_id];
        if(!compatible_sample(image_resolved)){
            XsAlias::Note("overlap",info.guest_address,image_resolved.info.pixel_format,
                          desc.view_info.format,image_resolved.info.size.width,image_resolved.info.size.height);
            image_id={};
            view_mip=view_slice=-1;
            bb_carry_from={};
        } else if (exact_fmt && info.pixel_format != image_resolved.info.pixel_format) {
            // Cannot reuse this image as we need the exact requested format.
            image_id = {};
        } else if (image_resolved.info.resources < info.resources) {
            // The image was clearly picked up wrong.
            FreeImage(image_id);
            image_id = {};
            LOG_WARNING(Render_Vulkan, "Image overlap resolve failed");
        } else if (image_resolved.usage.host_skip && desc.type != BindingType::Texture) {
            // bbport (2026-10-28): a reduced texture is only sampled; anything else gets the
            // full image (it uploads from guest memory, where the reduced one's data is).
            reduced_replaced++;
            FreeImage(image_id);
            image_id = {};
        }
    }
    // Create and register a new image
    if (!image_id) {
        const u32 skip = HostMipSkip(info, desc.type);
        {
            XsWork::Measure timing{xs_new_image};
            // Some single-level surfaces become mip chains immediately. Reserve the
            // native capacity up front for these small, square GPU destinations.
            // Do not expand guest coverage, views, or displace memory under pressure.
            const u32 width=info.size.width;
            bool reserve=!skip && !bb_carry_from && info.resources.levels==1 &&
                (desc.type==BindingType::Storage || desc.type==BindingType::RenderTarget) &&
                info.type==AmdGpu::ImageType::Color2D && info.resources.layers==1 &&
                info.num_samples==1 && info.num_bits==32 && info.size.depth==1 &&
                (width==128 || width==256 || width==512) && width==info.size.height &&
                info.tile_mode==AmdGpu::TileMode::Thin1DThin &&
                info.array_mode==AmdGpu::ArrayMode::Array1DTiledThin1 &&
                info.pitch==width && info.guest_size==width*width*4 &&
                (info.pixel_format==vk::Format::eR8G8B8A8Unorm ||
                 info.pixel_format==vk::Format::eR8G8B8A8Uint);
            if (reserve) {
                const auto mem=BbProcessMemory::Get();
                reserve=!mem.app_info_valid || mem.available_commit>768_MB;
                // Keep the guest extent at one mip. For the exact existing
                // chain dimensions only, cap speculative native capacity by
                // both live headroom and the most recent playback burst.
                static const bool early=!EmulatorSettingsImpl::Flag("BB_DISABLE_CHAIN453",false);
                if (!reserve && early && mem.app_info_valid && mem.available_commit>=380_MB &&
                    !bb_gc_objects_high.load(std::memory_order_relaxed)) {
                    static thread_local u64 start=0, used=0, count=0;
                    const auto now=BbProcessMemory::TickMilliseconds();
                    if(now-start>=1000){start=now; used=0;}
                    // Round the tail estimate up to a 64 KiB heap granule.
                    const u64 tail=((u64(width)*width*4/3 + 65536)/65536)*65536;
                    if (used+tail<=8_MB) {
                        used+=tail;
                        reserve=true;
                        if(++count<=3 || count%8==0)
                            std::printf("XsChain453 tick=%llu count=%llu width=%u KiB=%llu spare=%llu\n",
                                (unsigned long long)now,(unsigned long long)count,width,
                                (unsigned long long)(used>>10),(unsigned long long)(mem.available_commit>>20));
                    }
                }
            }
            if (reserve) {
                auto alloc=info;
                alloc.resources.levels=width==128?8:width==256?9:10;
                image_id=slot_images.insert(instance,runtime,slot_image_views,alloc,skip);
                slot_images[image_id].info=info;
                static thread_local u64 reserved=0;
                if (++reserved<=2 || reserved%8==0)
                    std::printf("XsReserve tick=%llu count=%llu width=%u type=%u\n",
                        (unsigned long long)BbProcessMemory::TickMilliseconds(),
                        (unsigned long long)reserved,width,unsigned(desc.type));
            } else {
                image_id = slot_images.insert(instance, runtime, slot_image_views, info, skip);
            }
        }
        RegisterImage(image_id);
        if (bb_carry_from && slot_images.is_allocated(bb_carry_from)) { // audit 2026-12-05 (audit_carry.py)
            Image& carried = slot_images[image_id];
            if (BbCopyBits(slot_images[bb_carry_from], carried)) {
                carried.flags &= ~ImageFlagBits::Dirty;
                carried.flags |= ImageFlagBits::GpuModified;
                static std::atomic<u32> carried_count{0};
                const u32 n = ++carried_count;
                if (n <= 16 || (n & 255) == 0) {
                    std::printf("Image twin: %s target at %#llx starts with the %s image's contents (%u)\n",
                                vk::to_string(carried.info.pixel_format).c_str(),
                                (unsigned long long)carried.info.guest_address,
                                vk::to_string(slot_images[bb_carry_from].info.pixel_format).c_str(), n);
                }
            }
        }
        bb_carry_from = {};
        if (skip) {
            const u64 count = ++reduced_images;
            if (slot_images[image_id].backing) reduced_bytes += slot_images[image_id].GetHostImageSize();
            if ((count & (count - 1)) == 0 || count % 1024 == 0) {
                std::printf("TextureMips: %llu textures reduced (%.1f MiB on the GPU, about "
                            "%.1f MiB without), %llu replaced by full images\n",
                            (unsigned long long)count, double(reduced_bytes) / 1048576.0,
                            double(reduced_bytes) * double(1u << (2 * skip)) / 1048576.0,
                            (unsigned long long)reduced_replaced);
            }
        }
    }

    Image& image = slot_images[image_id];
    image.tick_accessed_last = scheduler.CurrentTick();
    TouchImage(image);

    // If the image requested is a subresource of the image from cache record its location.
    if (view_mip > 0) {
        desc.view_info.range.base.level = view_mip;
    }
    if (view_slice > 0) {
        desc.view_info.range.base.layer = view_slice;
    }

    cached = FindImageCacheEntry{
        .address = info.guest_address,
        .size = info.guest_size,
        .extent = info.size,
        .format = info.pixel_format,
        .type = info.type,
        .exact_fmt = exact_fmt,
        .binding = desc.type,
        .levels = info.resources.levels,
        .layers = info.resources.layers,
        .generation = registry_generation.load(std::memory_order_relaxed),
        .image_id = image_id,
        .view_mip = view_mip,
        .view_slice = view_slice,
    };
    return image_id;
}

ImageId TextureCache::FindImageFromRange(VAddr address, size_t size, bool ensure_valid) {
    ImageIds image_ids;
    ForEachImageInRegion(address, size, [&](ImageId image_id, Image& image) {
        if (image.info.guest_address != address) {
            return;
        }
        if (ensure_valid && !image.SafeToDownload()) {
            return;
        }
        // bbport (2026-10-28): a reduced texture is never GPU-written: guest memory has its data,
        // and the callers' image copies and clears would address levels it leaves out.
        if (image.usage.host_skip) {
            return;
        }
        image_ids.push_back(image_id);
    });
    if (image_ids.size() == 1) {
        // Sometimes image size might not exactly match with requested buffer size
        // If we only found 1 candidate image use it without too many questions.
        return image_ids.back();
    }
    if (!image_ids.empty()) {
        for (s32 i = 0; i < image_ids.size(); ++i) {
            Image& image = slot_images[image_ids[i]];
            if (image.info.guest_size == size) {
                return image_ids[i];
            }
        }
        LOG_WARNING(Render_Vulkan,
                    "Failed to find exact image match for copy addr={:#x}, size={:#x}", address,
                    size);
    }
    return {};
}

ImageView& TextureCache::FindTexture(ImageId image_id, const ImageDesc& desc, ViewMemo* memo,
                                     bool refresh) {
    Image& image = slot_images[image_id];
    // XStation 2026-11-21 (twin.py): a sampled view in another D3D12 cast family reads a twin; no memo for it.
    if (refresh && desc.type != BindingType::Storage && !desc.view_info.is_storage &&
        BbNeedsTwin(image, desc.view_info.format)) {
        UpdateImage(image_id);
        bb_twin_allowed = true;
        ImageView& view = image.FindView(desc.view_info);
        bb_twin_allowed = false;
        return view;
    }
    if (desc.type == BindingType::Storage) {
        image.flags |= ImageFlagBits::GpuModified;
        if (readback_linear_images && (!image.info.props.is_tiled || image.info.size.width <= 8) &&
            image.info.guest_address != 0) {
            std::unique_lock lk{download_images_mutex};
            download_images.emplace(image_id);
        }
    }
    if (refresh) {
        UpdateImage(image_id);
    }
    if (memo && !BbToggle::Disabled(BbToggle::TextureViewMemo)) {
        if (memo->image_id == image_id && memo->backing == image.backing && memo->view_id) {
            return slot_image_views[memo->view_id];
        }
        ImageView& view = image.FindView(desc.view_info);
        const auto& ids = image.backing->image_view_ids;
        const u32 last = image.backing->last_view;
        memo->image_id = image_id;
        memo->backing = image.backing;
        memo->view_id = last < ids.size() && &slot_image_views[ids[last]] == &view ? ids[last]
                                                                                    : ids.back();
        return view;
    }
    return image.FindView(desc.view_info);
}

ImageView& TextureCache::FindRenderTarget(ImageId image_id, const ImageDesc& desc) {
    Image& image = slot_images[image_id];
    image.flags |= ImageFlagBits::GpuModified;
    if (readback_linear_images && (!image.info.props.is_tiled || image.info.size.width <= 8)) {
        std::unique_lock lk{download_images_mutex};
        download_images.emplace(image_id);
    }
    image.usage.render_target = 1u;
    UpdateImage(image_id);

    // Register meta data for this color buffer
    if (desc.info.meta_info.cmask_addr) {
        surface_metas.emplace(desc.info.meta_info.cmask_addr,
                              MetaDataInfo{.type = MetaType::CMask});
        image.info.meta_info.cmask_addr = desc.info.meta_info.cmask_addr;
    }

    if (desc.info.meta_info.fmask_addr) {
        surface_metas.emplace(desc.info.meta_info.fmask_addr,
                              MetaDataInfo{.type = MetaType::FMask});
        image.info.meta_info.fmask_addr = desc.info.meta_info.fmask_addr;
    }

    return image.FindView(desc.view_info, false);
}

ImageView& TextureCache::FindDepthTarget(ImageId image_id, const ImageDesc& desc) {
    Image& image = slot_images[image_id];
    image.flags |= ImageFlagBits::GpuModified;
    image.usage.depth_target = 1u;
    UpdateImage(image_id);

    // Register meta data for this depth buffer
    if (desc.info.meta_info.htile_addr) {
        surface_metas.emplace(desc.info.meta_info.htile_addr,
                              MetaDataInfo{.type = MetaType::HTile,
                                           .clear_mask = image.info.meta_info.htile_clear_mask});
        image.info.meta_info.htile_addr = desc.info.meta_info.htile_addr;
    }

    // If there is a stencil attachment, link depth and stencil.
    if (desc.info.stencil_addr != 0) {
        ImageId stencil_id{};
        ForEachImageInRegion(desc.info.stencil_addr, desc.info.stencil_size,
                             [&](ImageId image_id, Image& image) {
                                 if (image.info.guest_address == desc.info.stencil_addr) {
                                     stencil_id = image_id;
                                 }
                             });
        if (!stencil_id) {
            ImageInfo info{};
            info.guest_address = desc.info.stencil_addr;
            info.guest_size = desc.info.stencil_size;
            info.size = desc.info.size;
            stencil_id = slot_images.insert(instance, runtime, slot_image_views, info);
            RegisterImage(stencil_id);
        }
        Image& stencil_image = slot_images[stencil_id];
        TouchImage(stencil_image);
        // insert() above may have grown slot_images and moved every image, leaving `image`
        // pointing at freed storage: look the depth image up again.
        stencil_image.AssociateDepth(image_id, slot_images[image_id].image_uid);
    }

    return slot_images[image_id].FindView(desc.view_info, false);
}

// A large depth-only picture with one level and one layer, tiled: a shadow map. Only the GPU makes one, and this port never writes it back to game memory,
// so what lies there is never the picture (zeros after a start, other things' leftovers later).
static bool XsShadowMap(const Image& image) {
    const auto& i = image.info;
    return i.guest_size >= 16_MB && i.props.is_depth && !i.props.has_stencil && !i.props.is_volume && i.props.is_tiled &&
           i.resources.levels == 1 && i.resources.layers == 1 && i.num_samples <= 1 && image.backing;
}

void TextureCache::RefreshImage(Image& image) {
    if (False(image.flags & ImageFlagBits::Dirty) || image.info.num_samples > 1) {
        return;
    }
    if (XsShadowMap(image)) {
        const bool fresh = image.backing->state.layout == vk::ImageLayout::eUndefined;
        static u64 cleared = 0, kept = 0;
        if (fresh) { // zeros: what a load after a start contained
            scheduler.EndRendering();
            runtime.Transit(&image, vk::ImageLayout::eTransferDstOptimal, vk::PipelineStageFlagBits2::eClear, vk::AccessFlagBits2::eTransferWrite);
            runtime.FlushBarriers();
            scheduler.Record([target = image.GetImage()](vk::CommandBuffer cmdbuf) {
                const vk::ClearDepthStencilValue zero{0.0f, 0};
                const vk::ImageSubresourceRange all{vk::ImageAspectFlagBits::eDepth, 0, 1, 0, 1};
                cmdbuf.clearDepthStencilImage(target, vk::ImageLayout::eTransferDstOptimal, zero, all);
            });
            ++cleared;
        } else ++kept;
        if (fresh ? cleared <= 200 : (kept <= 20 || kept % 1000 == 0))
            std::printf("XsShadow tick=%llu %s cleared=%llu kept=%llu at=%llx MiB=%llu flags=%x drawn=%d\n", (unsigned long long)BbProcessMemory::TickMilliseconds(), fresh ? "new" : "same",
                        (unsigned long long)cleared, (unsigned long long)kept, (unsigned long long)image.info.guest_address, (unsigned long long)(image.info.guest_size >> 20), unsigned(image.flags), int(image.usage.depth_target));
        image.flags &= ~ImageFlagBits::Dirty;
        return;
    }
    BbStats::Timer timer{BbStats::t_refresh};

    RENDERER_TRACE;
    TRACE_HINT(fmt::format("{:x}:{:x}", image.info.guest_address, image.info.guest_size));

    if (True(image.flags & ImageFlagBits::MaybeCpuDirty) &&
        False(image.flags & ImageFlagBits::CpuDirty)) {
        const u64 hash = MaybeDirtyHash(image);
        if (image.hash == hash) {
            image.flags &= ~ImageFlagBits::MaybeCpuDirty;
            return;
        }
        image.hash = hash;
    }

    const u32 num_layers = image.info.resources.layers;
    const u32 num_mips = image.info.resources.levels;
    const bool is_gpu_modified = True(image.flags & ImageFlagBits::GpuModified);
    const bool is_gpu_dirty = True(image.flags & ImageFlagBits::GpuDirty);

    XsWork::Measure timing{xs_refresh};
    boost::container::small_vector<vk::BufferImageCopy, 14> image_copies;
    const u32 host_skip = image.usage.host_skip;
    const auto first_mip=xs_append_image==&image ? xs_append_level : host_skip;
    for (u32 m = first_mip; m < num_mips; m++) {
        const u32 width = std::max(image.info.size.width >> m, 1u);
        const u32 height = std::max(image.info.size.height >> m, 1u);
        const u32 depth =
            image.info.props.is_volume ? std::max(image.info.size.depth >> m, 1u) : 1u;
        const auto [mip_size, mip_pitch, mip_height, mip_offset] = image.info.mips_layout[m];

        // Protect GPU modified resources from accidental CPU reuploads.
        // bbport: every upload records the guest memory it saw, not only uploads of images
        // the GPU had already written. An image the GPU writes after an upload from the buffer
        // cache (GpuDirty: a storage image's first binding) or from a plain texture otherwise
        // had no reference, and the first CPU write anywhere in its page replaced the GPU's
        // contents with stale guest memory (a 1x1 exposure texture computed once: the
        // character creation preview went black after one frame).
        // Only for images the GPU writes or may write (small ones, targets, storage images): a
        // streamed texture hashed here cost the GPU thread its whole size again on every upload.
        const bool track = (is_gpu_modified && !is_gpu_dirty) || mip_size <= 64_KB ||
                           image.usage.storage || image.usage.render_target ||
                           image.usage.depth_target;
        if (track) {
            const u8* mip_addr = std::bit_cast<u8*>(image.info.guest_address) + mip_offset;
            const u64 mip_hash = XXH3_64bits(mip_addr, mip_size);
            // Reuse the existing hash. No new renderer-side guest reads.
            if(image.info.props.is_block && num_layers==1 && !is_gpu_modified && mip_size<=4096)
                Ahead483::upload(image.info.size.width,image.info.size.height,num_mips,
                    unsigned(image.info.pixel_format),m,unsigned(mip_size),mip_hash);
            if (is_gpu_modified && !is_gpu_dirty && image.mip_hashes[m] == mip_hash) {
                continue;
            }
            image.mip_hashes[m] = mip_hash;
        }

        const u32 extent_width = mip_pitch ? std::min(mip_pitch, width) : width;
        const u32 extent_height = mip_height ? std::min(mip_height, height) : height;
        image_copies.push_back({
            .bufferOffset = mip_offset,
            .bufferRowLength = mip_pitch,
            .bufferImageHeight = mip_height,
            .imageSubresource{
                .aspectMask = image.aspect_mask & ~vk::ImageAspectFlagBits::eStencil,
                .mipLevel = m - host_skip,
                .baseArrayLayer = 0,
                .layerCount = num_layers,
            },
            .imageOffset = {0, 0, 0},
            .imageExtent = {extent_width, extent_height, depth},
        });
    }

    if (image_copies.empty()) {
        image.flags &= ~ImageFlagBits::Dirty;
        return;
    }

    scheduler.EndRendering();

    // Only the newly appended level is being uploaded. Linear and simple
    // 8x8 microtiled levels are independent. Rebase the staging source,
    // leaving the actual destination subresource and guest layout intact.
    const ImageInfo* source=&image.info;
    ImageInfo tail;
    if (xs_append_image==&image && first_mip+1==num_mips && image_copies.size()==1 &&
        num_layers==1 && !host_skip && !source->props.is_block && !source->props.is_volume &&
        source->num_bits==32 && source->num_samples==1) {
        const auto [n,p,h,o]=source->mips_layout[first_mip];
        const bool micro=source->array_mode==AmdGpu::ArrayMode::Array1DTiledThin1 &&
            (source->tile_mode==AmdGpu::TileMode::Thin1DThin ||
             source->tile_mode==AmdGpu::TileMode::Display1DThin) &&
            (o%256)==0 && (p%8)==0 && (h%8)==0 && (n%256)==0;
        const bool linear=!source->props.is_tiled && (o%256)==0;
        static thread_local u64 considered=0, sliced=0, saved=0, bytes=0;
        if ((linear || micro) && n && o && o<=source->guest_size && n==source->guest_size-o &&
            u64(p)*h*4==n && image_copies.front().bufferOffset==o) {
            tail=*source;
            tail.size.width=std::max(1u,source->size.width>>first_mip);
            tail.size.height=std::max(1u,source->size.height>>first_mip);
            tail.resources.levels=1;
            tail.guest_address+=o;
            tail.guest_size=n;
            tail.pitch=p;
            tail.mips_layout[0]={n,p,h,0};
            image_copies.front().bufferOffset=0;
            source=&tail;
            ++sliced; saved+=o; bytes+=n;
        }
        if (++considered<=2 || (considered%32)==0)
            std::printf("XsTail tick=%llu count=%llu sliced=%llu saved=%llu bytes=%llu mode=%u array=%u tiled=%u\n",
                (unsigned long long)BbProcessMemory::TickMilliseconds(), (unsigned long long)considered,
                (unsigned long long)sliced,(unsigned long long)saved,(unsigned long long)bytes,
                unsigned(source->tile_mode), unsigned(source->array_mode), unsigned(source->props.is_tiled));
    }
    BbStats::image_upload_bytes.fetch_add(source->guest_size, std::memory_order_relaxed);
    auto [in_buffer, in_offset] = [&]{
        XsWork::Measure sampling{xs_get};
        return buffer_cache.ObtainBufferForImage(source->guest_address, source->guest_size);
    }();
    // XStation (2026-11-07): the key-guide icons (32x32, one level) as Xbox buttons (bb_xbox_prompts.h).
    if (image.info.guest_size == 1024 && num_mips == 1 && image.info.size.width == 32 &&
        image.info.size.height == 32) {
        if (const u8* xbox = BbXboxPrompts::Find(std::bit_cast<const u8*>(image.info.guest_address), 1024)) {
            auto& stream = buffer_cache.GetStreamBuffer();
            in_offset = stream.Copy(xbox, 1024, 256);
            in_buffer = &stream;
        }
    }
    const auto [buffer, offset] = [&]{
        XsWork::Measure sampling{xs_detile};
        return tile_manager.DetileUpload(
        in_buffer, in_offset, *source, {image_copies.data(), image_copies.size()});
    }();
    for (auto& copy : image_copies) {
        copy.bufferOffset += offset;
    }

    { XsWork::Measure sampling{xs_upload}; runtime.UploadImage(&image, buffer, image_copies); }
    { XsWork::Measure sampling{xs_limit}; runtime.LimitUploadBatch(); }
}

vk::Sampler TextureCache::GetSampler(const AmdGpu::Sampler& sampler,
                                     AmdGpu::BorderColorBuffer border_color_base,
                                     const bool is_depth, float extra_lod_bias) {
    // Compare and plain uses of one S# need separate samplers; so do extra LOD biases.
    const u64 hash = HashCombine(HashCombine(XXH3_64bits(&sampler, sizeof(sampler)), is_depth),
                                 u64(std::bit_cast<u32>(extra_lod_bias)));

    std::scoped_lock lock{samplers_mutex};
    const auto [it, new_sampler] = samplers.try_emplace(hash, instance, sampler, border_color_base,
                                                        is_depth, extra_lod_bias);
    if (new_sampler) {
        samplers.at(hash).lru_id = sampler_lru_cache.Insert(hash, gc_tick);
    } else {
        sampler_lru_cache.Touch(it->second.lru_id, gc_tick);
    }

    return it->second.Handle();
}

void TextureCache::RegisterImage(ImageId image_id) {
    BbStats::images_registered.fetch_add(1, std::memory_order_relaxed);
    Image& image = slot_images[image_id];
    ASSERT_MSG(False(image.flags & ImageFlagBits::Registered),
               "Trying to register an already registered image");
    image.flags |= ImageFlagBits::Registered;
    const u64 change=++registry_generation;
    XsDistrict::mutations.Add(this,change,image.info.guest_address,image.info.guest_size);
    XsDistrict::changes.Add(this,change,image.info.guest_address,image.info.guest_size);
    total_used_memory += Common::AlignUp(image.info.guest_size, 1024);
    ++image_count;
    image_bytes += image.info.guest_size;
    image.lru_id = lru_cache.Insert(image_id, gc_tick);
    image.lru_touched_tick = gc_tick;
    ForEachPage(image.info.guest_address, image.info.guest_size,
                [this, image_id](u64 page) { page_table[page].push_back(image_id); });
}

void TextureCache::UnregisterImage(ImageId image_id) {
    Image& image = slot_images[image_id];
    ASSERT_MSG(True(image.flags & ImageFlagBits::Registered),
               "Trying to unregister an already unregistered image");
    image.flags &= ~ImageFlagBits::Registered;
    const u64 change=++registry_generation;
    XsDistrict::mutations.Add(this,change,image.info.guest_address,image.info.guest_size);
    XsDistrict::changes.Add(this,change,image.info.guest_address,image.info.guest_size);
    lru_cache.Free(image.lru_id);
    total_used_memory -= Common::AlignUp(image.info.guest_size, 1024);
    --image_count;
    image_bytes -= image.info.guest_size;
    ForEachPage(image.info.guest_address, image.info.guest_size, [this, image_id](u64 page) {
        const auto page_it = page_table.find(page);
        if (page_it == nullptr) {
            UNREACHABLE_MSG("Unregistering unregistered page=0x{:x}", page << PageShift);
            return;
        }
        auto& image_ids = *page_it;
        const auto vector_it = std::ranges::find(image_ids, image_id);
        if (vector_it == image_ids.end()) {
            ASSERT_MSG(false, "Unregistering unregistered image in page=0x{:x}", page << PageShift);
            return;
        }
        image_ids.erase(vector_it);
    });
}

void TextureCache::TrackImage(ImageId image_id) {
    auto& image = slot_images[image_id];
    if (!(image.flags & ImageFlagBits::Registered)) {
        return;
    }
    const auto image_begin = image.info.guest_address;
    const auto image_end = image.info.guest_address + image.info.guest_size;
    if (image_begin == image.track_addr && image_end == image.track_addr_end) {
        return;
    }

    if (!image.IsTracked()) {
        // Re-track the whole image
        image.track_addr = image_begin;
        image.track_addr_end = image_end;
        tracker.UpdatePageWatchers<1>(image_begin, image.info.guest_size);
    } else {
        if (image_begin < image.track_addr) {
            TrackImageHead(image_id);
        }
        if (image.track_addr_end < image_end) {
            TrackImageTail(image_id);
        }
    }
}

void TextureCache::TrackImageHead(ImageId image_id) {
    auto& image = slot_images[image_id];
    if (!(image.flags & ImageFlagBits::Registered)) {
        return;
    }
    const auto image_begin = image.info.guest_address;
    if (image_begin == image.track_addr) {
        return;
    }
    ASSERT(image.track_addr != 0 && image_begin < image.track_addr);
    const auto size = image.track_addr - image_begin;
    image.track_addr = image_begin;
    tracker.UpdatePageWatchers<1>(image_begin, size);
}

void TextureCache::TrackImageTail(ImageId image_id) {
    auto& image = slot_images[image_id];
    if (!(image.flags & ImageFlagBits::Registered)) {
        return;
    }
    const auto image_end = image.info.guest_address + image.info.guest_size;
    if (image_end == image.track_addr_end) {
        return;
    }
    ASSERT(image.track_addr_end != 0 && image.track_addr_end < image_end);
    // The old partial page already has its one reference for this image.
    // Appending mips can extend that same page several times. Count only
    // pages beyond it so a single UntrackImage releases the whole range.
    const auto first_new_page = tracker.GetNextPageAddr(image.track_addr_end - 1);
    image.track_addr_end = image_end;
    if (first_new_page < image_end) {
        tracker.UpdatePageWatchers<1>(first_new_page, image_end - first_new_page);
    }
}

void TextureCache::UntrackImage(ImageId image_id) {
    auto& image = slot_images[image_id];
    if (!image.IsTracked()) {
        return;
    }
    const auto addr = image.track_addr;
    const auto size = image.track_addr_end - image.track_addr;
    image.track_addr = 0;
    image.track_addr_end = 0;
    if (size != 0) {
        tracker.UpdatePageWatchers<false>(addr, size);
    }
}

void TextureCache::UntrackImageHead(ImageId image_id) {
    auto& image = slot_images[image_id];
    const auto image_begin = image.info.guest_address;
    if (!image.IsTracked() || image_begin < image.track_addr) {
        return;
    }
    const auto addr = tracker.GetNextPageAddr(image_begin);
    const auto size = addr - image_begin;
    image.track_addr = addr;
    if (image.track_addr == image.track_addr_end) {
        // This image spans only 2 pages and both are modified,
        // but the image itself was not directly affected.
        // Cehck its hash later.
        MarkAsMaybeDirty(image_id, image);
    }
    tracker.UpdatePageWatchers<false>(image_begin, size);
}

void TextureCache::UntrackImageTail(ImageId image_id) {
    auto& image = slot_images[image_id];
    const auto image_end = image.info.guest_address + image.info.guest_size;
    if (!image.IsTracked() || image.track_addr_end < image_end) {
        return;
    }
    ASSERT(image.track_addr_end != 0);
    const auto addr = tracker.GetPageAddr(image_end);
    const auto size = image_end - addr;
    image.track_addr_end = addr;
    if (image.track_addr == image.track_addr_end) {
        // This image spans only 2 pages and both are modified,
        // but the image itself was not directly affected.
        // Cehck its hash later.
        MarkAsMaybeDirty(image_id, image);
    }
    tracker.UpdatePageWatchers<false>(addr, size);
}

// bbport: once a minute, what the game holds: VRAM, the texture cache, the old GPU-written
// tiled images the collector cannot free, and the process's own memory. A log ending in a
// crash after hours of play then shows what was growing.
void TextureCache::ReportMemory() {
    const auto now = std::chrono::steady_clock::now();
    static const auto report_interval = std::chrono::milliseconds(std::clamp<long>(
        EmulatorSettingsImpl::Number("BB_MEMORY_REPORT_MS",
            EmulatorSettingsImpl::Number("BB_MEMORY_REPORT_SECONDS",60)*1000),250,600000));
    if (now - memory_report_time < report_interval) {
        return;
    }
    const bool first = memory_report_time == std::chrono::steady_clock::time_point{};
    memory_report_time = now;
    if (first) {
        return; // a minute after the first submission, not at once
    }
    buffer_cache.ReportMemoryProfile();
    BbMemoryLedger::Summary(instance.GetAllocator(),runtime.GetStagingPool().AllocatedBytes());
    if (EmulatorSettingsImpl::Flag("BB_GUEST_MEMORY_REPORT",false)) {
        runtime_memory_report_committed();
    }
    std::printf("Page tracking: %llu KiB allocated\n",
                (unsigned long long)(tracker.TrackingMemoryBytes() >> 10));
    // Unused for a minute: the tick at the start of the second a minute ago.
    const u64 minute_tick = gc_tick_at_second[(gc_second - 60) % gc_tick_at_second.size()];
    u64 idle = 0, idle_bytes = 0, kept = 0, kept_bytes = 0;
    {
        std::scoped_lock lock{mutex};
        lru_cache.ForEachItemBelow(minute_tick, [&](ImageId image_id) {
            const auto& image = slot_images[image_id];
            ++idle;
            idle_bytes += image.info.guest_size;
            if (image.info.IsTiled() && image.SafeToDownload()) {
                ++kept;
                kept_bytes += image.info.guest_size;
            }
        });
    }
    const u64 vram = instance.CanReportMemoryUsage() ? instance.GetDeviceMemoryUsage() : 0;
    const auto process = BbProcessMemory::Get();
    if(EmulatorSettingsImpl::Flag("BB_MEMORY_ALLOCATION_TRACE",false)) {
        u64 cpu_images=0,gpu_images=0;
        {
            std::scoped_lock lock{mutex};
            lru_cache.ForEachItemBelow(gc_tick+1,[&](ImageId id) {
                const auto& image=slot_images[id];
                if(!image.backing)return;
                (True(image.flags & ImageFlagBits::GpuModified) ? gpu_images : cpu_images)+=image.GetHostImageSize();
            });
        }
        VmaTotalStatistics stats{};vmaCalculateStatistics(instance.GetAllocator(),&stats);
        std::printf("GPU allocation totals: %llu KiB; staging %llu KiB (uploads %llu KiB); CPU-backed images %llu KiB, GPU-written images %llu KiB\n",
            (unsigned long long)(stats.total.statistics.allocationBytes>>10),
            (unsigned long long)(runtime.GetStagingPool().AllocatedBytes()>>10),
            (unsigned long long)(runtime.GetStagingPool().UploadAllocatedBytes()>>10),
            (unsigned long long)(cpu_images>>10),(unsigned long long)(gpu_images>>10));
    }
    std::printf("Memory: VRAM %llu MiB; textures %llu (%llu MiB), unused for a minute %llu "
                "(%llu MiB), of them GPU-written tiled %llu (%llu MiB); process %llu MiB "
                "committed, %llu MiB in RAM\n",
                (unsigned long long)(vram >> 20), (unsigned long long)image_count,
                (unsigned long long)(image_bytes >> 20), (unsigned long long)idle,
                (unsigned long long)(idle_bytes >> 20), (unsigned long long)kept,
                (unsigned long long)(kept_bytes >> 20),
                (unsigned long long)(process.private_bytes >> 20),
                (unsigned long long)(process.working_set >> 20));
    std::fflush(stdout);
    if (const char* directory = std::getenv("BB_MEMORY_SNAPSHOT_DIR")) {
        VmaTotalStatistics stats{};
        vmaCalculateStatistics(instance.GetAllocator(), &stats);
        std::printf("Allocator: %u allocations, %llu MiB used in %llu MiB blocks; staging %llu MiB\n",
                    stats.total.statistics.allocationCount,
                    (unsigned long long)(stats.total.statistics.allocationBytes >> 20),
                    (unsigned long long)(stats.total.statistics.blockBytes >> 20),
                    (unsigned long long)(runtime.GetStagingPool().AllocatedBytes() >> 20));
        char* json = nullptr;
        // Bound diagnostic disk usage to the latest 15 minutes at 5-second intervals.
        // Never retain allocation snapshots in process memory.
        vmaBuildStatsString(instance.GetAllocator(), &json, VK_TRUE);
        if (json) {
            static unsigned index = 0;
            const unsigned slot=index++ % 180;
            const auto path = fmt::format("{}/vma-{:03}.json", directory, slot);
            if (FILE* file = std::fopen(path.c_str(), "wb")) {
                std::fputs(json, file);
                std::fclose(file);
                const auto timeline=fmt::format("{}/timeline.csv",directory);
                if(FILE* ledger=std::fopen(timeline.c_str(),slot==0 ? "w" : "a")) {
                    if(slot==0)std::fputs("tick_ms,sequence,file,vma_allocation_bytes,vma_block_bytes,staging_bytes,process_private_bytes,working_set_bytes\n",ledger);
                    std::fprintf(ledger,"%llu,%u,vma-%03u.json,%llu,%llu,%llu,%llu,%llu\n",
                        (unsigned long long)BbProcessMemory::TickMilliseconds(),index,slot,
                        (unsigned long long)stats.total.statistics.allocationBytes,
                        (unsigned long long)stats.total.statistics.blockBytes,
                        (unsigned long long)runtime.GetStagingPool().AllocatedBytes(),
                        (unsigned long long)process.private_bytes,(unsigned long long)process.working_set);
                    std::fclose(ledger);
                }
            }
            vmaFreeStatsString(instance.GetAllocator(), json);
        }
    }
}

u64 TextureCache::RetireStreamingImages(u64 target_bytes) {
    const bool sliced = target_bytes <= 4_MB;
    u32 count = 0;
    // Called with the texture mutex held, at a draw boundary. Recent images stay
    // cached; GPU-written contents and resources currently being bound are never
    // discarded. The CPU guest copy remains authoritative for these candidates.
    if (gc_tick < 2 || !target_bytes) return 0;
    u64 bytes = 0;
    u32 examined = 0;
    lru_cache.ForEachItemBelow(gc_tick - 2, [&](ImageId id) {
        if (++examined > 4096 || bytes >= target_bytes || (sliced && count >= 12)) return true;
        auto& image = slot_images[id];
        if (!image.info.guest_address || image.binding.is_bound || image.binding.is_target ||
            image.tick_accessed_last >= scheduler.CurrentTick() ||
            True(image.flags & (ImageFlagBits::GpuModified | ImageFlagBits::GpuDirty))) {
            return false;
        }
        if (!image.backing) return false;
        bytes += image.GetHostImageSize();
        ++count;
        FreeImage(id);
        return false;
    });
    return bytes;
}

void TextureCache::EnsureStreamingHeadroom() {
    static const u64 headroom =
        EmulatorSettingsImpl::Number("BB_STREAM_HEADROOM_MB", 0) * 1024ull * 1024;
    if (!headroom) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < streaming_check_time) return;
    streaming_check_time = now + std::chrono::milliseconds(16);
    const auto before = BbProcessMemory::Get();
    if (!before.app_info_valid || before.available_commit >= headroom) return;

    // Keep a margin after collection so every following draw does not wait again.
    // A full Finish forces every completed operation through in the next draw.
    // With at least 256 MiB left, let ordinary submissions retire small batches.
    // Below that watermark retain the original emergency path and its drain policy.
    if(before.available_commit<256_MB)Pressure472(runtime,before.available_commit,true);
    const bool sliced = before.available_commit >= 256_MB &&
                        !EmulatorSettingsImpl::Flag("BB_STREAM_FORCE_DRAIN", false);
    Route478::Scope stream478(Route478::Headroom,(unsigned)(before.available_commit>>20));
    const u64 target = sliced ? 4_MB : headroom + 128_MB - before.available_commit;
    u64 retired;
    {
        std::scoped_lock lock{mutex};
        retired = RetireStreamingImages(target);
    }
    // FreeImage queues destruction behind GPU work. Waiting and draining here,
    // before the next draw's bindings, actually returns the memory in time.
    // Also complete buffers/images already retired by the regular collectors.
    const bool drain = !sliced && (!EmulatorSettingsImpl::Flag("BB_STREAM_DRAIN_BACKOFF", false) ||
        streaming_drain_policy.ShouldDrain(retired, before.available_commit,
                                           BbProcessMemory::TickMilliseconds()));
    if (drain) scheduler.Finish();
    {
        std::scoped_lock lock{mutex};
        scheduler.PopPendingOperations();
    }
    runtime.GetStagingPool().ReclaimCompletedUploads();
    const auto after = BbProcessMemory::Get();
    if (drain) streaming_drain_policy.DidDrain(after.available_commit,
                                              BbProcessMemory::TickMilliseconds());
    std::printf("Streaming headroom: tick=%llu app=%llu->%llu KiB available=%llu->%llu KiB "
                "CPU-backed images retired=%llu KiB; synchronized=%u; GPU-written images retained\n",
                (unsigned long long)BbProcessMemory::TickMilliseconds(),
                (unsigned long long)(before.app_bytes >> 10),
                (unsigned long long)(after.app_bytes >> 10),
                (unsigned long long)(before.available_commit >> 10),
                (unsigned long long)(after.available_commit >> 10),
                (unsigned long long)(retired >> 10), unsigned(drain));
    // If no reclaimable copies remain, don't turn a genuine live-set shortage
    // into a GPU wait on every draw. A later submission may age more resources.
    streaming_check_time = std::chrono::steady_clock::now() +
        std::chrono::milliseconds(after.available_commit >= headroom ? 16 :
             sliced ? (retired ? 24 : 80) : 250);
}

// audit 2026-12-05 (item 19): read by Scheduler::PopPendingOperations (no frame budget while this is set)
std::atomic<bool> bb_gc_objects_high{false};

void TextureCache::GarbageCollectImages() {
    static u64 xs_spared=0, xs_evicted=0;
    bool allow_recent = false;
    u64 measured_blocks = 0;
    u64 current_app_mib = 0;
    u64 raw_gpu_mib = 0;
    // Optional developer comparison. No file polling unless enabled at launch.
    const auto read_mode = [] {
        const char* dir = std::getenv("BB_GPU_USER_DIR");
        if (!dir) return 0;
        const auto path = std::string(dir) + "\\recent-textures.txt";
        if (auto* f = std::fopen(path.c_str(), "rb")) {
            const auto mode = std::fgetc(f);
            std::fclose(f);
            if (mode == 'T') return 3;
            if (mode >= '0' && mode <= '2') return mode - '0';
        }
        return 2;
    };
    static const int initial_mode = read_mode();
    static int mode = initial_mode == 3 ? 2 : initial_mode;
    const bool keep_recent = mode > 0;
    if (instance.CanReportMemoryUsage()) {
        total_used_memory = instance.GetDeviceMemoryUsage();
        raw_gpu_mib = total_used_memory >> 20;
        // bbport: on integrated GPUs (Steam Deck) the usage covers system-memory heaps holding
        // much more than images (buffers backing guest memory), and the startup budget left
        // ~1 GB after its 8 GB system reserve: usage stayed above the critical mark, so the
        // collector evicted images used two or three frames ago on every submission and wrote
        // GPU-written ones back. Compare with the driver's current budget instead.
        // BB_GC_BUDGET_MB=N: this rule with a fixed budget on any GPU (tests on a desktop).
        static const u64 forced_budget = [] {
            const char* env = std::getenv("BB_GC_BUDGET_MB");
            return env ? std::strtoull(env, nullptr, 10) << 20 : 0;
        }();
        if (instance.IsIntegrated() || forced_budget) {
            const u64 budget = forced_budget ? forced_budget : instance.GetDeviceMemoryBudgetNow();
            if (budget != 0) {
                trigger_gc_memory = budget / 10 * 7;
                pressure_gc_memory = budget / 100 * 85;
                critical_gc_memory = budget / 100 * 95;
            }
                // ports 2026-12-10 (ports_texture.py): app_budget, the GPU marks by the whole app's memory
                if (budget != 0 && BbPortFixes::On(BbPortFixes::AppBudgetBit)) {
                    static auto app_measured = std::chrono::steady_clock::time_point{};
                    static u64 app_usage = 0, app_limit = 0;
                    const auto app_now = std::chrono::steady_clock::now();
                    if (app_now - app_measured >= std::chrono::milliseconds(250)) {
                        app_measured = app_now;
                        const auto app = BbProcessMemory::Get();
                        if (app.app_info_valid) {
                            app_usage = app.app_bytes;
                            app_limit = app.app_bytes + app.available_commit;
                        }
                    }
                    if (app_limit > 1024ull * 1024 * 1024) {
                        const u64 app_pressure = app_limit - 450ull * 1024 * 1024;
                        const u64 app_critical = app_limit - 300ull * 1024 * 1024;
                        if (app_usage < app_pressure) {
                            pressure_gc_memory = budget / 100 * 95;
                            critical_gc_memory = budget;
                            current_app_mib = app_usage >> 20;
                            // Keep the original emergency path. Never relax heap or app limits.
                            allow_recent = keep_recent && app_usage != 0 &&
                                app_usage + 768_MB < app_limit && total_used_memory < budget;
                        }
                        if (app_usage >= app_critical) {
                            total_used_memory = std::max<u64>(total_used_memory, critical_gc_memory);
                        } else if (app_usage >= app_pressure) {
                            total_used_memory = std::max<u64>(total_used_memory, pressure_gc_memory);
                        }
                        static bool app_logged = false;
                        if (!app_logged) {
                            app_logged = true;
                            std::printf("Texture cache: app_budget on: GPU marks %llu / %llu MiB while the app is under "
                                        "%llu MiB, then evicting by app memory (aggressive from %llu MiB); app now %llu of %llu MiB\n",
                                        (unsigned long long)((budget / 100 * 95) >> 20), (unsigned long long)(budget >> 20),
                                        (unsigned long long)(app_pressure >> 20), (unsigned long long)(app_critical >> 20),
                                        (unsigned long long)(app_usage >> 20), (unsigned long long)(app_limit >> 20));
                        }
                    }
                }
        }
    }
    // XStation 2026-11-21: also by the number of memory objects (see gc_objects.py in Bloodborne-AllocFallback-20261121):
    // the Xbox refused new D3D12 heaps at about 1,260 of them (each texture is its own) with memory to spare.
    if (instance.CanReportMemoryUsage()) {
        static const u64 object_cap = [] {
            const char* env = std::getenv("BB_GC_OBJECT_CAP");
            return env ? std::strtoull(env, nullptr, 10) : 600ull; // tenth version: 600 (was 800)
        }();
        if (object_cap) {
            VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{};
            vmaGetHeapBudgets(instance.GetAllocator(), budgets);
            u64 objects = 0;
            for (const auto& budget : budgets) {
                objects += budget.statistics.blockCount;
            }
            measured_blocks = objects;
            bb_gc_objects_high.store(objects >= object_cap + 250, std::memory_order_relaxed); // audit item 19
            if (objects >= object_cap) {
                const u64 raised = objects >= object_cap + 250 ? pressure_gc_memory : trigger_gc_memory;
                total_used_memory = std::max<u64>(total_used_memory, raised);
                static auto object_report = std::chrono::steady_clock::time_point{};
                const auto now = std::chrono::steady_clock::now();
                if (now - object_report >= std::chrono::seconds(10)) {
                    object_report = now;
                    std::printf("Texture cache: %llu memory objects (cap %llu): idle textures go%s\n",
                                (unsigned long long)objects, (unsigned long long)object_cap,
                                objects >= object_cap + 250 ? ", GPU-written ones written back too" : "");
                }
            }
        }
    }
    // bbport: gc_tick (one per guest submission, hundreds a second) at each of the last 64
    // seconds, for ages in seconds. The usage compared is all of our VRAM, not only images: on a
    // discrete GPU it stays over the trigger, where an age of 16 ticks (~3 frames) would evict
    // every texture briefly off screen and upload it again. Below the pressure mark an image goes
    // once unused for BB_GC_IDLE_SECONDS (20): the textures of an area left behind.
    // (From bbport 0.3, deadinside28/bloodborne_pc 4d4d208.)
    const u64 second = u64(std::chrono::duration_cast<std::chrono::seconds>(
                               std::chrono::steady_clock::now().time_since_epoch())
                               .count());
    if (second != gc_second) {
        gc_second = second;
        if (initial_mode == 3 && second % 2 == 0) {
            const int next = read_mode();
            if (next <= 2) mode = next;
        }
        if (second % 5 == 0) {
            std::printf("XsResidence mode=%d blocks=%llu app=%llu gpu=%llu images=%llu created=%llu evicted=%llu spared=%llu tick=%llu\n",
                mode, (unsigned long long)measured_blocks, (unsigned long long)current_app_mib,
                (unsigned long long)raw_gpu_mib, (unsigned long long)image_count,
                (unsigned long long)BbStats::images_registered.load(std::memory_order_relaxed),
                (unsigned long long)xs_evicted, (unsigned long long)xs_spared,
                (unsigned long long)BbProcessMemory::TickMilliseconds());
        }
        gc_tick_at_second[second % gc_tick_at_second.size()] = gc_tick;
    }
    ReportMemory();
    static const u64 idle_seconds = [] {
        const char* env = std::getenv("BB_GC_IDLE_SECONDS");
        return std::clamp<u64>(env ? std::strtoull(env, nullptr, 10) : 20, 1, 63);
    }();
    // The tick at the start of that second (an older one where no submission came then).
    const u64 idle_tick =
        gc_tick_at_second[(second - idle_seconds) % gc_tick_at_second.size()];
    // Last used a minute ago or more (lru_touched_tick: real use, not the collector's Touch).
    const u64 minute_tick = gc_tick_at_second[(second - 60) % gc_tick_at_second.size()];
    std::scoped_lock lock{mutex};
    // A unified-memory title can exhaust its app budget while Vulkan still
    // reports room in its GPU heap. Reclaim only old images whose authoritative
    // contents remain on the CPU, using the normal fence-deferred deletion path.
    static const u64 clean_threshold = EmulatorSettingsImpl::Number("BB_CLEAN_GC_THRESHOLD_MB", 0) * 1024ull * 1024;
    const auto clean_now = std::chrono::steady_clock::now();
    if (clean_threshold && clean_now-clean_gc_time >= std::chrono::milliseconds(250)) {
        clean_gc_time=clean_now;
        if (BbProcessMemory::Get().private_bytes >= clean_threshold) {
            if(EmulatorSettingsImpl::Flag("BB_HOST_HEAP_TRIM",false)) BbProcessMemory::TrimUnusedHeapCaches();
            const u64 before=std::min(idle_tick, gc_tick-std::min<u64>(16,gc_tick));
            u32 examined=0, removed=0;
            u64 bytes=0;
            lru_cache.ForEachItemBelow(before,[&](ImageId id) {
                if (++examined>1024 || removed>=64) return true;
                auto& image=slot_images[id];
                if (True(image.flags & ImageFlagBits::GpuModified)) return false;
                bytes+=image.info.guest_size; ++removed;
                FreeImage(id);
                return false;
            });
            if(removed) std::printf("Unified memory cleanup: retired %u idle CPU-backed textures (%llu MiB); GPU-written images retained\n",removed,(unsigned long long)(bytes>>20));
            if(EmulatorSettingsImpl::Flag("BB_TRIM_ZERO_PRIVATE",false)) {
                const auto reclaimed=runtime_memory_trim_zero_private(128ull*1024*1024);
                if(reclaimed)std::printf("Unified memory cleanup: decommitted %llu MiB of verified-zero private guest pages\n",reclaimed>>20);
            }
        }
    }
    // Pace housekeeping only under low pressure. Allocation fallback,
    // immediate headroom and high-water collectors are unaffected.
    const auto xs_now=BbProcessMemory::TickMilliseconds();
    static u64 next_report=0, next_trim=0, pause_until=0, last_evicted=0;
    static unsigned long long groups=0;
    // Delay only routine LRU work during texture streaming. Image allocation
    // fallback and the independent headroom/pressure paths still run.
    static const bool yield_gc = !EmulatorSettingsImpl::Flag("BB_DISABLE_GC_YIELD",false);
    static u64 next_probe=0, yield_until=0, yield_count=0;
    const bool can_yield = yield_gc && mode==2 && measured_blocks && measured_blocks<760 &&
        current_app_mib && current_app_mib<4670 && raw_gpu_mib<1750 &&
        total_used_memory<pressure_gc_memory;
    if (can_yield && xs_now>=next_probe &&
        (xs_new_image.calls.load(std::memory_order_relaxed)>=4 ||
         xs_refresh.calls.load(std::memory_order_relaxed)>=32)) {
        next_probe=xs_now+32;
        const auto available=BbProcessMemory::Get();
        if (available.app_info_valid && available.available_commit>=450_MB)
            yield_until=xs_now+40;
        else yield_until=0;
    }
    if (xs_now>=next_report) {
        next_report=xs_now+250;
        if (yield_count) {
            std::printf("XsYield448 tick=%llu skipped=%llu\n",
                (unsigned long long)xs_now,(unsigned long long)yield_count);
            yield_count=0;
        }
        const auto take=[](std::atomic<u64>& x){return (unsigned long long)x.exchange(0,std::memory_order_relaxed);};
        const auto made=take(xs_new_image.calls), make_us=take(xs_new_image.time_us);
        const auto uploads=take(xs_refresh.calls), upload_us=take(xs_refresh.time_us);
        const auto runs=take(xs_collect.calls), gc_us=take(xs_collect.time_us);
        const auto expanded=take(xs_expand.calls), expand_us=take(xs_expand.time_us);
        const auto obtain=take(xs_get.time_us), detile=take(xs_detile.time_us);
        const auto upl=take(xs_upload.time_us), limit=take(xs_limit.time_us);
        if (made>=6 || expanded || uploads>24 || make_us+upload_us>15000 || gc_us>1500)
            std::printf("XsTex tick=%llu new=%llu time=%llu expand=%llu exp_us=%llu refresh=%llu time=%llu get=%llu detile=%llu upload=%llu limit=%llu gc=%llu evict=%llu\n",
                (unsigned long long)xs_now,made,make_us,expanded,expand_us,uploads,upload_us,obtain,detile,upl,limit,gc_us,
                (unsigned long long)(xs_evicted-last_evicted));
        const auto retired=take(xs_dispose.calls), retire_us=take(xs_dispose.time_us);
        if (retired || retire_us)
            std::printf("XsRetire tick=%llu n=%llu us=%llu\n",(unsigned long long)xs_now,retired,retire_us);
        if (gc_us>1500 || xs_evicted>last_evicted)
            std::printf("XsBurst tick=%llu made=%llu new_us=%llu refresh=%llu refresh_us=%llu runs=%llu gc_us=%llu evict=%llu blocks=%llu app=%llu\n",
                (unsigned long long)xs_now,made,make_us,uploads,upload_us,runs,gc_us,
                (unsigned long long)(xs_evicted-last_evicted),(unsigned long long)measured_blocks,(unsigned long long)current_app_mib);
        if (groups) {
            std::printf("XsGroups tick=%llu groups=%llu evict=%llu\n",
              (unsigned long long)xs_now,groups,(unsigned long long)(xs_evicted-last_evicted));
            groups=0;
        }
        if (made>=8) pause_until=xs_now+250;
        last_evicted=xs_evicted;
    }
    if (Holes525::Mode() && xs_now >= Holes525::next) { // see Holes525 above
        namespace H = Holes525;
        H::next = xs_now + 250;
        const auto began = std::chrono::steady_clock::now();
        for (auto& entry : H::blocks) {
            entry.second.last = entry.second.used;
            entry.second.used = 0;
            entry.second.count = entry.second.stuck = 0;
        }
        const auto place = [&](const Image& image) -> VkDeviceMemory {
            if (!image.info.props.is_block || !image.backing || !image.backing->image.allocation) return VK_NULL_HANDLE;
            VmaAllocationInfo2 a{};
            vmaGetAllocationInfo2(instance.GetAllocator(), image.backing->image.allocation, &a);
            if (a.dedicatedMemory || a.blockSize < 8_MB) return VK_NULL_HANDLE;
            auto& b = H::blocks[a.allocationInfo.deviceMemory];
            b.size = a.blockSize;
            return a.allocationInfo.deviceMemory;
        };
        const auto movable = [&](const Image& image) {
            return image.backing_images.size() == 1 && image.usage.texture && !image.usage.storage && !image.usage.render_target &&
                   !image.usage.depth_target && !image.usage.vo_surface && !image.scene_proxy && !image.binding.is_bound &&
                   !image.binding.is_target && image.info.guest_address &&
                   False(image.flags & (ImageFlagBits::GpuModified | ImageFlagBits::GpuDirty));
        };
        lru_cache.ForEachItemBelow(gc_tick + 1, [&](ImageId id) {
            const Image& image = slot_images[id];
            if (const auto memory = place(image)) {
                auto& b = H::blocks[memory];
                b.used += image.backing->image.size_bytes;
                ++b.count;
                b.stuck += !movable(image);
            }
        });
        u64 held = 0, used = 0;
        for (auto it = H::blocks.begin(); it != H::blocks.end();) {
            auto& b = it->second;
            if (!b.count) {
                if (it->first == H::target) {
                    ++H::emptied;
                    H::target = VK_NULL_HANDLE;
                }
                it = H::blocks.erase(it);
                continue;
            }
            if (!b.first) b.first = xs_now;
            if (b.used > b.last) b.grown = xs_now;
            held += b.size;
            used += b.used;
            ++it;
        }
        // Only a block that is old enough and no longer filling up.
        const auto empty_enough = [&](const H::Block& b, u64 part) {
            return b.used * part <= b.size && b.first + 10000 <= xs_now;
        };
        u32 thin = 0;
        {
            std::scoped_lock guard{H::lock};
            H::sparse.clear();
            for (const auto& [memory, b] : H::blocks) {
                if (empty_enough(b, 3)) H::sparse.push_back(memory);
            }
            thin = u32(H::sparse.size());
        }
        const auto leaves = [&](const H::Block& b) {
            const u64 others = (held - b.size) - (used - b.used); // free room in the other blocks
            return !b.stuck && empty_enough(b, 4) && b.count <= 48 && held - used >= 40_MB && others >= b.used + 4_MB;
        };
        if (H::target) {
            auto& b = H::blocks[H::target];
            // A texture that came back into the block it was to leave (no other block had room for its size) would go
            // out and in for ever: after the third time, or 30 s, this block is left alone for a minute.
            if (b.used + H::sent > b.last) ++b.back;
            if (b.back >= 3 || H::since + 30000 <= xs_now) {
                b.first = xs_now + 50000;
                b.back = 0;
                ++H::given_up;
                H::target = VK_NULL_HANDLE;
            } else if (!leaves(b)) {
                H::target = VK_NULL_HANDLE;
            }
        }
        H::sent = 0;
        if (!H::target) {
            u64 least = ~0ull;
            for (const auto& [memory, b] : H::blocks) {
                if (leaves(b) && b.grown + 2000 <= xs_now && b.used < least) {
                    least = b.used;
                    H::target = memory;
                    H::since = xs_now;
                }
            }
        }
        if (H::target && H::since == xs_now) H::blocks[H::target].back = 0;
        if (H::target && H::Mode() == 1 && xs_now >= pause_until) { // not while new textures stream in
            // Few at a time: making one again costs about half a millisecond on the Xbox.
            boost::container::static_vector<ImageId, 3> out;
            u64 bytes = 0;
            bool waits = false;
            lru_cache.ForEachItemBelow(gc_tick + 1, [&](ImageId id) {
                const Image& image = slot_images[id];
                if (place(image) != H::target) return false;
                // Making it again must not wait for the pager's file: only when its game memory is there, or when
                // nobody has used it for five seconds.
                if (!xs_range_in_ram525(image.info.guest_address, image.info.guest_size) &&
                    image.lru_touched_tick >= gc_tick_at_second[(second - 5) % gc_tick_at_second.size()]) {
                    waits = true;
                    ++H::paged;
                    return false;
                }
                out.push_back(id);
                bytes += image.backing->image.size_bytes;
                return out.size() == out.capacity() || bytes >= 1_MB;
            });
            for (const auto id : out) FreeImage(id);
            H::moved += out.size();
            H::moved_bytes += bytes;
            H::sent = bytes;
            if (out.empty() && waits) { // not now: another block first
                H::blocks[H::target].first = xs_now + 20000;
                H::target = VK_NULL_HANDLE;
            }
        }
        ++H::looks;
        H::look_us += u64(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - began).count());
        if (xs_now >= H::report) {
            H::report = xs_now + 5000;
            // The allocator's own count over everything it holds: what is held but nobody's is a fact here, not an estimate.
            VmaBudget budgets[VK_MAX_MEMORY_HEAPS]{};
            vmaGetHeapBudgets(instance.GetAllocator(), budgets);
            u64 all_held = 0, all_used = 0, all_blocks = 0;
            for (const auto& heap : budgets) {
                all_held += heap.statistics.blockBytes;
                all_used += heap.statistics.allocationBytes;
                all_blocks += heap.statistics.blockCount;
            }
            std::printf("XsHoles525 tick=%llu blocks=%zu heldMiB=%llu usedMiB=%llu thin=%u moved=%llu movedKiB=%llu emptied=%llu "
                        "paged=%llu given_up=%llu given_back=%llu looks=%llu us=%llu allHeldMiB=%llu allUsedMiB=%llu allBlocks=%llu\n",
                        (unsigned long long)xs_now, H::blocks.size(), (unsigned long long)(held >> 20), (unsigned long long)(used >> 20),
                        thin, (unsigned long long)H::moved, (unsigned long long)(H::moved_bytes >> 10), (unsigned long long)H::emptied,
                        (unsigned long long)H::paged, (unsigned long long)H::given_up, (unsigned long long)H::kept_place, (unsigned long long)H::looks,
                        (unsigned long long)H::look_us, (unsigned long long)(all_held >> 20), (unsigned long long)(all_used >> 20),
                        (unsigned long long)all_blocks);
        }
    }
    if (total_used_memory < trigger_gc_memory) return;
    if (can_yield && xs_now<yield_until) { ++yield_count; return; }
    const bool paced=mode==2 && measured_blocks && measured_blocks<800 && raw_gpu_mib<1750 &&
        current_app_mib && current_app_mib<4200 && total_used_memory<pressure_gc_memory;
    // Several dependent caches use one texture registry generation. A
    // separate cleanup on nearly every frame disrupts all those lookups.
    // Keep normal throughput in a few small groups while memory allows it.
    // Use the exact same age, safety checks and deferred GPU lifetime.
    if (paced) {
        if (xs_now<next_trim || xs_now<pause_until) return;
        next_trim=xs_now+120;
    }
    XsWork::Measure gc_timing{xs_collect};
    bool pressured = false;
    bool aggresive = false;
    u64 below_tick = 0;
    size_t num_deletions = 0;
    u32 visited = 0;

    // Submission ticks advance hundreds of times a second. Using only 80 ticks
    // under pressure caused an immediate purge on camera changes. Use the same
    // LRU cutoff as normal cleanup while there is headroom. Keep cold eviction,
    // allocation-failure reclaim, and the hard object safeguard intact.
    const bool grace = allow_recent && measured_blocks && measured_blocks < 1040 &&
                       total_used_memory < critical_gc_memory;
    const auto configure = [&](bool allow_aggressive) {
        pressured = total_used_memory >= pressure_gc_memory;
        aggresive = allow_aggressive && total_used_memory >= critical_gc_memory;
        const u64 ticks_to_destroy = std::min<u64>(aggresive ? 160 : pressured ? 80 : 16, gc_tick);
        below_tick = gc_tick - ticks_to_destroy;
        if ((!pressured || grace) && !aggresive) {
            below_tick = std::min(below_tick, idle_tick);
        }
        num_deletions = aggresive ? 40 : pressured ? 20 : paced ? 5 : 10;
        visited = 0;
    };
    const auto clean_up = [&](ImageId image_id) {
        if (num_deletions == 0 || ++visited > 256) {
            return true;
        }
        auto& image = slot_images[image_id];
        // A short absence should not force a fresh allocation and upload on return.
        // Touch only the LRU position. The original use tick must remain unchanged
        // so the extra grace expires even if collection visits the same image often.
        if (mode == 2 && grace && !aggresive && measured_blocks < 1000 &&
            raw_gpu_mib < 2020 && current_app_mib < 4250 &&
            image.lru_touched_tick >= gc_tick_at_second[(second - 45) % gc_tick_at_second.size()] &&
            !image.usage.render_target && !image.usage.depth_target && !image.usage.storage &&
            image.info.guest_address && image.backing && image.GetHostImageSize() <= 128_KB &&
            False(image.flags & (ImageFlagBits::GpuModified | ImageFlagBits::GpuDirty))) {
            ++xs_spared;
            lru_cache.Touch(image.lru_id, gc_tick);
            return false;
        }
        const bool download = image.SafeToDownload();
        const bool tiled = image.info.IsTiled();
        // bbport: images that cannot go now (GPU-written: their contents exist only here, and
        // tiled ones cannot be written back at all) neither use up the deletions nor stay first
        // in line. The oldest ten being such render targets stopped the collector for good, and
        // VRAM grew with every area visited up to the pressure mark (~10 GB on 16 GB; a 6 GB
        // card stayed over its critical mark with 0 evictions until ErrorOutOfDeviceMemory).
        // Past the critical mark, one unused for a minute goes all the same, unwritten (render
        // targets of an area left behind): out of VRAM the game would crash instead.
        static const bool allow_drop = EmulatorSettingsImpl::Flag("BB_GC_DROP_TILED", true);
        const bool drop = allow_drop && tiled && download && aggresive && image.lru_touched_tick < minute_tick;
        if (!drop && ((tiled && download) || (download && !pressured))) {
            if (tiled && download) {
                ++gc_kept;
                gc_kept_bytes += image.info.guest_size;
            }
            lru_cache.Touch(image.lru_id, gc_tick);
            return false;
        }
        --num_deletions;
        if (drop) {
            ++gc_dropped;
        } else if (download) {
            // bbport: synchronously, while the image still protects its pages. A deferred
            // write-back landed after FreeImage had unprotected them, over whatever the game
            // had meanwhile stored there (e.g. its heap after unloading an area).
            DownloadImageMemory(image_id, true);
            ++gc_downloads;
        }
        ++gc_evictions;
        ++xs_evicted;
        FreeImage(image_id);
        if (total_used_memory < critical_gc_memory) {
            if (aggresive) {
                num_deletions >>= 2;
                aggresive = false;
                return false;
            }
            if (pressured && total_used_memory < pressure_gc_memory) {
                num_deletions >>= 1;
                pressured = false;
            }
        }
        return false;
    };

    // Try to remove anything old enough and not high priority.
    const u64 before_group=xs_evicted;
    configure(false);
    gc_kept = gc_kept_bytes = 0;
    lru_cache.ForEachItemBelow(below_tick, clean_up);

    if (total_used_memory >= critical_gc_memory) {
        // If we are still over the critical limit, run an aggressive GC
        configure(true);
        gc_kept = gc_kept_bytes = 0;
        lru_cache.ForEachItemBelow(below_tick, clean_up);
    }
    // bbport: evictions under memory pressure, at most every 5 s (BB_FRAME_STATS or not).
    if (xs_evicted!=before_group) ++groups;
    if (pressured || gc_downloads != 0) {
        const auto now = std::chrono::steady_clock::now();
        if (now - gc_report_time >= std::chrono::seconds(5)) {
            std::printf("Texture cache: memory pressure, %llu of %llu MiB (critical %llu): "
                        "%llu images evicted, %llu written back since the last report; "
                        "%llu old GPU-written tiled images kept (%llu MiB), %llu dropped\n",
                        (unsigned long long)(total_used_memory >> 20),
                        (unsigned long long)(pressure_gc_memory >> 20),
                        (unsigned long long)(critical_gc_memory >> 20),
                        (unsigned long long)gc_evictions, (unsigned long long)gc_downloads,
                        (unsigned long long)gc_kept, (unsigned long long)(gc_kept_bytes >> 20),
                        (unsigned long long)gc_dropped);
            std::printf("XsCache keep=%d grace=%d blocks=%llu app=%llu gpu=%llu evicted=%llu tick=%llu\n",
                int(keep_recent), int(grace), (unsigned long long)measured_blocks,
                (unsigned long long)current_app_mib, (unsigned long long)raw_gpu_mib,
                (unsigned long long)gc_evictions, (unsigned long long)BbProcessMemory::TickMilliseconds());
            gc_report_time = now;
            gc_evictions = gc_downloads = gc_dropped = 0;
        }
    }
}

void TextureCache::GarbageCollectSamplers() {
    total_used_samplers = samplers.size();
    if (total_used_samplers < trigger_gc_samplers) {
        return;
    }
    std::scoped_lock lock{samplers_mutex};
    bool pressured = false;
    bool aggresive = false;
    u64 ticks_to_destroy = 0;
    size_t num_deletions = 0;

    const auto configure = [&](bool allow_aggressive) {
        pressured = total_used_samplers >= pressure_gc_samplers;
        aggresive = allow_aggressive && total_used_samplers >= critical_gc_samplers;
        ticks_to_destroy = aggresive ? 160 : pressured ? 80 : 16;
        ticks_to_destroy = std::min(ticks_to_destroy, gc_tick);
        num_deletions = aggresive ? 40 : pressured ? 20 : 10;
    };
    const auto clean_up = [&](u64 hash) {
        if (num_deletions == 0) {
            return true;
        }
        --num_deletions;
        const size_t lru_id = samplers.at(hash).lru_id;
        samplers.erase(hash);
        sampler_lru_cache.Free(lru_id);
        return false;
    };

    // Try to remove anything old enough and not high priority.
    configure(false);
    sampler_lru_cache.ForEachItemBelow(gc_tick - ticks_to_destroy, clean_up);

    if (total_used_samplers >= critical_gc_samplers) {
        // If we are still over the critical limit, run an aggressive GC
        configure(true);
        sampler_lru_cache.ForEachItemBelow(gc_tick - ticks_to_destroy, clean_up);
    }
}

void TextureCache::RunGarbageCollector() {
    Route478::Scope collect478(Route478::Cache);
    SCOPE_EXIT {
        ++gc_tick;
    };

    GarbageCollectImages();
    GarbageCollectSamplers();
    XsRefill(instance,runtime,slot_image_views);
    Finished459().Fill(runtime);
}

void TextureCache::TouchImage(const Image& image) {
    if (image.lru_touched_tick == gc_tick) {
        return;
    }
    image.lru_touched_tick = gc_tick;
    lru_cache.Touch(image.lru_id, gc_tick);
}

void TextureCache::DeleteImage(ImageId image_id) {
    Image& image = slot_images[image_id];
    ASSERT_MSG(!image.IsTracked(), "Image was not untracked");
    ASSERT_MSG(False(image.flags & ImageFlagBits::Registered), "Image was not unregistered");

    // Remove any registered meta areas.
    const auto& meta_info = image.info.meta_info;
    if (meta_info.cmask_addr) {
        surface_metas.erase(meta_info.cmask_addr);
    }
    if (meta_info.fmask_addr) {
        surface_metas.erase(meta_info.fmask_addr);
    }
    if (meta_info.htile_addr) {
        surface_metas.erase(meta_info.htile_addr);
    }

    {
        std::unique_lock lk{download_images_mutex};
        if (download_images.contains(image_id)) {
            download_images.erase(image_id);
        }
    }

    // Reclaim image and any image views it references.
    scheduler.DeferOperation([this, image_id] {
        XsWork::Measure sampling{xs_dispose};
        Image& image = slot_images[image_id];
        Finished459().Retire(runtime,image,slot_image_views);
        for (auto& backing : image.backing_images) {
            for (const ImageViewId image_view_id : backing.image_view_ids) {
                slot_image_views.erase(image_view_id);
            }
        }
        slot_images.erase(image_id);
    });
}

} // namespace VideoCore
