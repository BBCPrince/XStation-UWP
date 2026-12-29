#include "shared506.h"
#include "extent417.h"
#include <type_traits>
#include "ready401.h"
#include "pages400.h"
#include "stream399.h"
#include "mesh477.h"
#include "read479.h"
#include "sync481.h"
extern "C" unsigned long long xs_find_mesh_start(unsigned long long,unsigned,unsigned,unsigned long long);
#include "compare390.h"
#include "read425.h"
#include "range376.h"
extern "C" void xs_pace_surge(unsigned);
#include "append355.h"
#include "mesh456.h"
#include "slice350.h"
#include "shelf348.h"
#include "discard345.h"
extern "C" unsigned xs_geo_read(void*,unsigned);
extern "C" int xs_geo_write(const void*,unsigned);
#include <chrono>
#include "atlas300.h"
#include "map405.h"
#include "centers357.h"
extern "C" void xs_mark_geometry(unsigned char* zones,unsigned n,std::uint64_t base){
    XsForecast::Atlas atlas;
    XsForecast::Plan prior;
    atlas.Load(prior,false);
    XsForecast::MapGeometry(prior,zones,n,base);
}

#include "guide299.h"
extern "C" void xs_stamp_clear(void);
extern "C" uint64_t xs_stamp_get(void);
extern "C" uint64_t xs_stamp_probe(uintptr_t,uint64_t);
extern "C" void xs_warm_offer(uintptr_t,uint64_t);
extern "C" void xs_warm_report(unsigned);
extern "C" void xs_trace422(unsigned);
extern "C" unsigned xs_kind_set422(unsigned);
extern "C" unsigned xs_cold419(uintptr_t,uint64_t);
extern "C" void xs_wave(unsigned,unsigned,unsigned);
#include "fused295.h"
#include <atomic>
namespace XsIndex {inline std::atomic<uint64_t> fast{0},tried{0};}
extern "C" int xs_index_span(uintptr_t,void*,size_t,unsigned,uint32_t*);
extern "C" uint32_t xs_emit_indices(void* out,const void* in,size_t n,unsigned width) {
    auto dst=static_cast<unsigned char*>(out);
    auto src=static_cast<const unsigned char*>(in);
    return width==2?XsIndex::Emit<uint16_t>(dst,src,n):XsIndex::Emit<uint32_t>(dst,src,n);
}
#include "stream290.h"
extern "C" void xs_mesh_reasons(unsigned long long*);
#include "assist278.h"
extern "C" void xs_mesh_begin(uintptr_t,uint64_t);
extern "C" void xs_mesh_end(void);
namespace XsAssist { inline thread_local uint64_t saved=0,fast=0; }
extern "C" void xs_mesh_move(void* out,const void* in,size_t n){
    XsAssist::fast+=n;
    XsAssist::saved+=XsAssist::job.Move((unsigned char*)out,(const unsigned char*)in,n);
}
#include "mesh270.h"
// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "bbport_memory_ledger.h"
#include "bbport_fault_profile.h"
#include <chrono>
#include <array>
#include <map>
#include <unordered_map>
#include <algorithm>
#include <bit>
#include <cstdlib>
#include <mutex>
#include <atomic>
#include <vector>
#include <magic_enum/magic_enum.hpp>
#include "bbport_copy.h"
#include "bbport_toggles.h"
#include "bbport_process_memory.h"
#include "common/alignment.h"
#include "core/memory.h"
#include "core/emulator_settings.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/buffer_cache/memory_tracker.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_runtime.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/texture_cache.h"
#include "bb_bound_arena.h"
#include "guard324.h"
#include "crowd.h"
#include "resident.h"
#include "video_core/page_manager.h"

#include <vk_mem_alloc.h>

extern "C" int xs_blank_chunk538(uintptr_t at, int wipe);
namespace VideoCore {
std::unique_ptr<Buffer> TryMesh477(const Vulkan::Instance&);
bool XsShareArenaMemory(){
    return Crowd::Mode()=='O';
}


static constexpr size_t GDS_BUFFER_SIZE = 64_KB;
struct ArenaCall {
    u64 addr{}, bytes{};
    bool write{}, texel{};
    char kind{'-'};
};
static thread_local ArenaCall arena_call;
namespace {
// A mirror comparison reads only its private CPU snapshot and a dedicated
// transfer destination. The callback owns both until the GPU has signalled.
// It never captures a live guest pointer or a staging-pool allocation.
struct Verify400 {
    std::unique_ptr<Buffer> download;
    std::vector<u8> original;
    std::vector<vk::BufferCopy> ranges;
    std::atomic<unsigned> state{0};
    void Finish(){
        const auto* bytes=download->mapped_data.data();
        bool valid=true;
        for(const auto& r:ranges){
            if(std::memcmp(bytes+r.dstOffset,original.data()+r.dstOffset,r.size)){
                valid=false;break;
            }
        }
        state.store(valid?2:3,std::memory_order_release);
    }
};
struct CompletedWrites : XsPage400::Writers {
    const Vulkan::Scheduler* owner{};
    u64 direct{}, staged{}, checked{}, invalid{}, latest{};
    XsCompare::Policy compare390;
    std::shared_ptr<Verify400> proof;
    u64 delayed{},validated{},limited{};
    void Poll(){
        if(!proof)return;
        const auto value=proof->state.load(std::memory_order_acquire);
        if(value<2)return;
        ++validated;++checked;
        if(value==3)++invalid;
        std::printf("XsValidation queued=%llu complete=%llu invalid=%llu narrow=%llu\n",
             (unsigned long long)delayed,(unsigned long long)validated,
             (unsigned long long)invalid,(unsigned long long)limited);
        proof->state.store(0,std::memory_order_relaxed);
    }
    void Close(){
        Poll(); proof.reset(); Reset();
        direct=staged=checked=invalid=latest=delayed=validated=limited=0;
        compare390={};
        owner=nullptr;
    }
};
CompletedWrites completed;
}
void NoteMappedWrite(const Vulkan::Scheduler* s,const Buffer* b,u64 offset,u64 len) {
    if(b->mem_type==MemoryType::HostCached && b->cpu_addr && s==completed.owner)
        completed.Stamp(b->cpu_addr+offset,len,s->CurrentTick());
}
bool MapDense(const Vulkan::Scheduler* s) {return s==completed.owner;}

static constexpr size_t STREAM_BUFFER_SIZE = 128_MB;

static u64 ArenaClockMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
static bool CaptureBufferTiming() {
    static const bool on=[] {
        const char* env=std::getenv("BB_FLICKER_DETECT");
        return env && env[0]=='2';
    }();
    return on;
}
static u64 ArenaClockUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// audit 2026-12-05: updated at every submit (CollectUnmappedArenas); binds read it instead of the clock.
static std::atomic<u64> audit_coarse_ms{0};
static u64 AuditCoarseMs() {
    const u64 v = audit_coarse_ms.load(std::memory_order_relaxed);
    return v ? v : ArenaClockMs();
}

// A renderer-owned, read-only copy of CPU mesh data. Multiple fragments
// can share an upload buffer without sharing guest ownership or forcing
// an existing VkBuffer to grow. No live suballocation is ever overwritten.
// The ordinary cache remains authoritative for storage, images and GPU data.
// One draw-side owner, the same lifetime boundary as MeshStore::Collect.
// A ticket from a destroyed store cannot be valid in a later renderer.
static u64 xsSlabLifetime=1;
class MeshStore {
    static constexpr u64 Page=TRACKER_BYTES_PER_PAGE, Stripe=64_KB;
    static_assert(Page==4096);
    static constexpr u64 StripeBits=16, RegionBits=22, Max=1ull<<40;
    struct Region {
        std::atomic<u64> version[64]{};
        u16 tracked[64]{};
        // Number of outstanding slab ranges intersecting each stripe, including
        // obsolete entries awaiting retirement. Only accessed under watch_mutex.
        u32 retained[64]{};
    };
    struct Slab {
        std::unique_ptr<Buffer> buffer;
        u64 tail{},used{},tick{},born{};
        XsShelf::Lease lease;
        bool rolling416=false,overflow421=false;
        std::vector<std::pair<VAddr,u32>> ranges;
    };
    struct Item { Slab* slab; u32 offset,size; u64 version; u32 width,highest; u64 tag; bool speculative=false; u64 witness=0; bool relocated=false; bool map405=false; unsigned slot416=~0u; bool expanded419=false; };
    u64 next_tag=0, extended=0, discarded=0, matched=0, early=0;
    Crowd::FillProfile learning;
    Map405::Plan filePlan;
    XsForecast::Plan guide;
    XsForecast::Atlas atlas;
    uint64_t xsDistributed=0,xsHandled=0,xsAsked=0,xsBreakdown[12]{};
    void SumWork(u32 bytes){
        unsigned long long v[12];
        xs_mesh_reasons(v);
        for(unsigned i=0;i<12;++i)xsBreakdown[i]+=v[i];
        xsDistributed+=XsAssist::saved;xsHandled+=XsAssist::fast;xsAsked+=bytes;
        XsAssist::saved=XsAssist::fast=0;
    }
    PageManager& tracker;
    std::array<std::unique_ptr<Region>,(Max>>RegionBits)> regions{};
    std::array<std::atomic<u64>,(Max>>(RegionBits+6))> active{};
    std::mutex watch_mutex;
    std::atomic<u64> version{1};
    std::unordered_map<VAddr,Item> items;
    std::vector<std::unique_ptr<Slab>> slabs;
    u64 suffix456=0,suffixBytes456=0,burst456=0;
    u64 last_check=0,hits=0,fills=0,uploaded=0,no_space=0,expired=0;
    static constexpr size_t slab_bytes=XsReady401::Bytes, capacity=896_MB;
    // Fresh or fully fence-retired coherent slabs. No partially used slab is reset.
    Mesh477::Pool<Buffer> retiring399;
    size_t reserve399=0;
    u64 reused399=0, held399=0;
    std::vector<std::unique_ptr<Buffer>> spares;
    u64 last_fill=0, spare_hits=0, cold=0, copy_us=0, alloc_us=0;
    std::unique_ptr<Buffer> NewSlab(const Vulkan::Instance& instance) {
        const auto begin=ArenaClockUs();
        auto b=std::make_unique<Buffer>(instance,0,slab_bytes,MemoryType::Stream,XsReady401::Label);
        alloc_us+=ArenaClockUs()-begin;
        if(b->mapped_data.empty() || !b->is_coherent)return {};
        return b;
    }
    // Derive the bound from the exact immutable bytes we publish. Never
    // scan write-combined upload memory or retain a pointer into a draw.
    template<class T, class Copy>
    static u32 CopyIndices(u8* dst,u32 bytes,Copy& copy) {
        static thread_local std::vector<T> scratch;
        const u32 count=bytes/sizeof(T);
        if (scratch.size()<count) scratch.resize(count);
        copy(reinterpret_cast<u8*>(scratch.data()));
        T high=0;
        for(u32 i=0;i<count;++i)high=std::max(high,scratch[i]);
        std::memcpy(dst,scratch.data(),bytes);
        return u32(high);
    }
    // The draw thread alone creates region tables. Faults take watch_mutex;
    // no table is erased or moved while this renderer is alive.
    bool Fresh(VAddr addr,u32 size,u64 epoch) const {
        const auto last=(addr+size-1)>>StripeBits;
        for (u64 n=addr>>StripeBits;n<=last;++n) {
            const auto* r=regions[n>>6].get();
            if (!r || r->version[n&63].load(std::memory_order_acquire)>epoch) return false;
        }
        return true;
    }
    // Use one watcher per covered page regardless of how many subsets
    // alias it. Losing a watcher invalidates *all* snapshots on that stripe.
    template<bool add, bool retiring=false> u64 Watches(VAddr addr,u64 size) {
        if (!size || addr>=Max) return 0;
        const u64 end=addr+std::min<u64>(size,Max-addr);
        std::scoped_lock guard(watch_mutex);
        u64 stamp=0,run=0,count=0;
        auto flush=[&]{
            if (count) {
                const bool tracing422=Crowd::RawMode()=='t';
                unsigned before422=tracing422?xs_kind_set422(add?1u:(retiring?2u:3u)):0u;
                tracker.UpdatePageWatchers<add>(run,count);
                if(tracing422)xs_kind_set422(before422);
            }
            count=0;
        };
        for (u64 p=addr&~(Stripe-1);p<end;p+=Stripe) {
            auto& r=regions[p>>RegionBits];
            if (!r) {
                if constexpr(add) {
                    r=std::make_unique<Region>();
                    active[p>>(RegionBits+6)].fetch_or(1ull<<((p>>RegionBits)&63),std::memory_order_release);
                }
                else { p|=(1ull<<RegionBits)-Stripe; continue; }
            }
            const auto slot=(p>>StripeBits)&63;
            auto& tracked=r->tracked[slot];
            static_assert(!(add && retiring));
            if constexpr (add) ++r->retained[slot];
            if constexpr (retiring) {
                // A sibling slab can hold a fresh, overlapping snapshot. Only
                // the last release drops the stripe's remaining page watches.
                // Faults still clear affected watches immediately, irrespective
                // of this count. New snapshots re-arm them under this same lock.
                if (--r->retained[slot]) continue;
            }
            if (!add && !tracked) continue;
            const u32 lo=addr<=p ? 0 : u32((addr-p)/Page);
            const u32 hi=u32((std::min<u64>(Stripe,end-p)+Page-1)/Page);
            const u16 mask=u16((1u<<hi)-(1u<<lo));
            u32 bits=retiring ? tracked : mask&(add ? ~tracked : tracked);
            if(!bits) continue;
            // Fresh() covers whole 64 KiB stripes. Once one watched page
            // is invalidated, every mesh snapshot on this stripe is stale.
            // Drop exactly those outstanding mesh references in runs. Other
            // owners keep their own tracker references and page permissions.
            if constexpr(!add && !retiring) {
                if(Load407::RetireStripe423())bits=tracked;
            }
            if constexpr(add) tracked|=mask;
            else {
                if(!stamp)stamp=version.load(std::memory_order_relaxed)+1;
                r->version[slot].store(stamp,std::memory_order_release);
                IndexVersions::Changed(p,Stripe);
                tracked&=~bits;
            }
            while(bits) {
                const auto start=std::countr_zero(bits);
                const auto span=std::countr_one(bits>>start);
                const u64 at=p+start*Page;
                if(count && run+count!=at)flush();
                if(!count)run=at;
                count+=span*Page;
                bits&=~(((1u<<span)-1u)<<start);
            }
        }
        flush();
        if(stamp)version.store(stamp,std::memory_order_release);
        return version.load(std::memory_order_relaxed);
    }
public:
    const BufferCache* owner;
    explicit MeshStore(const BufferCache* cache, PageManager& pm) : tracker(pm),owner(cache) {}
    ~MeshStore() {
        retiring399.stop();
        ++xsSlabLifetime;
        for(const auto& s:slabs) for (auto [at,len]:s->ranges) Watches<false,true>(at,len);
    }
    void Invalidate(VAddr at,u64 bytes) {
        if(at>=Max || !bytes)return;
        if(bytes<=(1ull<<RegionBits)-(at&((1ull<<RegionBits)-1)) &&
           !(active[at>>(RegionBits+6)].load(std::memory_order_acquire)&(1ull<<((at>>RegionBits)&63))))return;
        Watches<false>(at,bytes);
    }
    bool Touch(Vulkan::Scheduler& scheduler,Crowd::Ticket& group) {
        if(group.retirement!=xsSlabLifetime)return false;
        // The node address is stable across rehash. Every erase retires
        // its entire generation before this lookup. A larger upload of an
        // existing key can supersede the exact handle without a CPU store.
        for(unsigned i=0;i<group.count;i++){
            const auto& p=group.parts[i];
            if(static_cast<const Item*>(p.owner)->tag!=p.tag){
                ++Crowd::stats.extra[0];return false;
            }
        }
        const auto current=version.load(std::memory_order_acquire);
        if(current!=group.version) {
            for(unsigned i=0;i<group.count;i++) {
                const auto& part=group.parts[i];
                if(!Fresh(part.address,part.bytes,group.version))return false;
            }
            if(current!=version.load(std::memory_order_acquire))return false;
            group.version=current;
        }
        const auto now=AuditCoarseMs(),tick=scheduler.CurrentTick();
        for(unsigned i=0;i<group.count;i++) {
            auto* slab=static_cast<Slab*>(group.parts[i].slab);
            slab->used=now;
            slab->tick=tick;
        }
        return true;
    }
    void Collect(Vulkan::Scheduler& scheduler,u64 now,const Vulkan::Instance& instance) {
        const bool prepare=(Crowd::Mode()=='G'||(Crowd::Mode()=='S'||Crowd::Mode()=='O'));
        if(xsAsked){
            if(xsAsked>=128*1024){
                auto* s=xsBreakdown;
                const auto f=Crowd::serial.load()-1;
                std::printf("XsSpan frame=%u asked=%llu epoch=%llu vma=%llu unmapped=%llu paged=%llu access=%llu invalid=%llu private=%llu shared=%llu\n",f,s[0],s[1],s[2],s[3],s[4],s[5],s[6],s[7],s[8]);
                std::printf("XsSplit frame=%u ready=%llu peer=%llu attempted=%llu\n",f,xsHandled,xsDistributed,xsAsked);
            }
            xsAsked=xsHandled=xsDistributed=0;
            std::memset(xsBreakdown,0,sizeof(xsBreakdown));
        }
        if(prepare){
            auto tried=XsIndex::tried.exchange(0);
            auto sent=XsIndex::fast.exchange(0);
            if(tried>=262144)std::printf("XsIndex frame=%u tried=%llu sent=%llu\n",Crowd::serial.load()-1,
                static_cast<unsigned long long>(tried),static_cast<unsigned long long>(sent));
            learning.Frame(spares.size());
        }
        if(prepare && fills) {
            if(!retiring399.started()) {
                spares.reserve(Mesh477::Max);
                retiring399.start([gpu=&instance]() -> std::unique_ptr<Buffer> {
                    const auto before=BbProcessMemory::Get();
                    if(!before.app_info_valid || before.available_commit<368_MB)return {};
                    if(!xs506_claim(XS506_MESH,8192,before.available_commit>>20))return {};
                    auto b=TryMesh477(*gpu);
                    const auto after=BbProcessMemory::Get();
                    if(!after.app_info_valid || after.available_commit<352_MB)return {};
                    return b;
                });
            }
            const auto app=BbProcessMemory::Get();
            const size_t parked=spares.size()+retiring399.size();
            const auto room=app.app_info_valid?app.available_commit>>20:0;
            xs506_held(XS506_MESH,(unsigned)parked*8192u);
            reserve399=xs506_mesh(room,parked,slabs.size(),Mesh477::target(room,parked,slabs.size()));
            // A completion can be consumed even when fresh allocation is
            // paused. Keep the existing 896 MiB bound including in-flight work.
            retiring399.service(spares,reserve399,room>=368 && (!xs506_enabled() || room>=xs506_reserve()+8) && slabs.size()<80);
            reused399=retiring399.recycled.load(std::memory_order_relaxed);
            last_fill=now;
        } else if(!prepare && fills && now>=last_fill+60) {
            last_fill=now;
            const auto app=BbProcessMemory::Get();
            if(app.app_info_valid){
                const auto target=app.available_commit<480_MB?0u:6u;
                if(spares.size()>target)spares.pop_back();
                else if(app.available_commit>752_MB && spares.size()<target &&
                        slabs.size()+spares.size()+retiring399.size()<capacity/slab_bytes)
                    if(auto b=NewSlab(instance))spares.push_back(std::move(b));
            }
        }
        // Retire idle slabs in small batches before streaming consumes the reserve.
        if (now<last_check+65) return;
        last_check=now;
        const auto live=slabs.size()*slab_bytes;
        const auto budget=BbProcessMemory::Get().available_commit;
        const u64 ttl=(live>=672_MB || budget<448_MB) ? 350 :
                      (live>=544_MB || budget<544_MB) ? 700 :
                      live>=416_MB ? 1600 : 6000;
        unsigned remaining=live>=672_MB ? 8 : 4;
        for (auto it=slabs.begin();it!=slabs.end();) {
            auto* s=it->get();
            if(s->rolling416 ? now<s->lease.until && budget>=480_MB && live<760_MB :
               s->lease.Keep(now,budget,live)){++it;continue;}
            if (now<s->used+ttl || !scheduler.IsFree(s->tick)) { ++it; continue; }
            for (auto [at,len]:s->ranges) {
                const auto j=items.find(at);
                if(j!=items.end() && j->second.slab==s){
                    if(j->second.speculative)discarded+=j->second.size;
                    items.erase(j);
                }
                Watches<false,true>(at,len);
            }
            // A binding can move to another submission within the draw.
            // Hold its underlying VkBuffer through this tick as well.
            if(prepare && budget>=352_MB && spares.size()+retiring399.size()<reserve399) {
                retiring399.retire(std::move(s->buffer),[&](auto callback){
                    scheduler.DeferOperation(std::move(callback));
                });
                ++held399;
            }else{
                auto hold=std::shared_ptr<Buffer>(std::move(s->buffer));
                scheduler.DeferOperation([hold]{});
            }
            ++xsSlabLifetime;
            it=slabs.erase(it);
            ++expired;
            if (!--remaining) break;
        }
        static thread_local u64 last_pool_log=0;
        if(now<last_pool_log+1000)return;
        last_pool_log=now;
        if(prepare && fills)std::printf("XsMesh477 tick=%llu room=%llu target=%zu idle=%zu held=%zu made=%llu recycled=%llu passed=%llu trim=%llu denied=%llu bg_us=%llu cold=%llu cold_us=%llu used=%llu\n",
            (unsigned long long)BbProcessMemory::TickMilliseconds(),(unsigned long long)(budget>>20),
            reserve399,spares.size(),retiring399.size(),
            (unsigned long long)retiring399.built.load(),(unsigned long long)retiring399.recycled.load(),
            (unsigned long long)retiring399.delivered.load(),(unsigned long long)retiring399.trimmed.load(),
            (unsigned long long)retiring399.refused.load(),(unsigned long long)retiring399.workerUs.load(),
            (unsigned long long)cold,(unsigned long long)alloc_us,(unsigned long long)spare_hits);
        if(prepare && fills)std::printf("XsRecycle tick=%llu offered=%llu ready=%llu waiting=%zu reserve=%zu free=%llu\n",
              (unsigned long long)now,(unsigned long long)held399,(unsigned long long)reused399,
              retiring399.size(),reserve399,(unsigned long long)(budget>>20));
        if(fills)
            std::printf("XsMeshPool tick=%llu live=%zu spare=%zu used=%llu cold=%llu missed=%llu retired=%llu filled=%llu uploadMiB=%llu copyus=%llu allocus=%llu\n",
              (unsigned long long)now,slabs.size()*8,spares.size()*8,(unsigned long long)spare_hits,
              (unsigned long long)cold,(unsigned long long)no_space,(unsigned long long)expired,
              (unsigned long long)fills,(unsigned long long)(uploaded>>20),(unsigned long long)copy_us,(unsigned long long)alloc_us);
        if (MeshUploads::Trace() && fills)
            std::printf("Mesh store: hits=%llu fills=%llu uploaded_kib=%llu live_mib=%zu fallback=%llu expired=%llu\n",
                (unsigned long long)hits,(unsigned long long)fills,(unsigned long long)(uploaded>>10),
                slabs.size()*(slab_bytes>>20),(unsigned long long)no_space,(unsigned long long)expired);
    }
    template<class Check,class Copy>
    std::pair<const Buffer*,u64> Obtain(const Vulkan::Instance& instance,Vulkan::Scheduler& scheduler,
                                       VAddr at,u32 bytes,Check allowed,Copy copy,u32 hint=~0u,u64 hinted_stamp=0,bool rolling416=false,unsigned limit421=13) {
        if(!at || !bytes || bytes>slab_bytes || at>=Max || bytes>Max-at)return {};
        const bool pre=hint!=~0u;
        const auto width=pre ? hint : (MeshUploads::input=='I' ? MeshUploads::index_width : 0u);
        if(width && ((width!=2 && width!=4) || bytes%width))return {};
        const auto now=AuditCoarseMs();
        if(auto it=items.find(at);it!=items.end()) {
            auto& item=it->second;
            if constexpr (std::is_invocable_v<Copy&,u8*,u32>) {
                // Until first use only, fill a draw-requested suffix in the
                // private slack, never in a live draw or a neighbouring slot.
                if(XsExtent417::Extend(item.size,bytes,item.width,width,item.map405 &&
                      item.slab->rolling416,item.speculative,pre) &&
                   item.offset+u64(bytes)<=item.slab->tail &&
                   allowed() && Fresh(at,item.size,item.version)) {
                    const u32 start=item.size;
                    const u32 delta=bytes-start;
                    auto* slab=item.slab;
                    Watches<true>(at+start,delta);
                    slab->ranges.emplace_back(at+start,delta);
                    copy(slab->buffer->mapped_data.data()+item.offset+start,start);
                    // Lead and suffix now share the original epoch. A concurrent
                    // write or a reused stripe rejects both, like any normal fill.
                    if(Fresh(at,bytes,item.version)) {
                        item.size=bytes;
                        item.witness=0;
                        IndexVersions::Changed(at+start,delta);
                        ++filePlan.roll.suffixCount;
                        filePlan.roll.suffixBytes+=delta;
                        filePlan.roll.suffixSaved+=start;
                    }
                }
            }
            const auto current=version.load(std::memory_order_acquire);
            if(item.size>=bytes && (!width || item.width==width) &&
               (!item.speculative || (XsExtent417::Prefix(item.size,bytes,item.width,width,item.map405 && item.slab->rolling416) && allowed())) &&
                (item.version==current || Fresh(at,item.size,item.version))){
                if(pre)return {};
                item.version=current;
                if(item.speculative){
                    item.speculative=false;
                    if(item.map405){
                        if(item.size>bytes){++filePlan.roll.prefixCount;filePlan.roll.prefixBytes+=bytes;}
                        if(item.expanded419)filePlan.roll.use419+=bytes;
                        if(item.slab->overflow421)filePlan.roll.used421+=bytes;
                        filePlan.used+=bytes;++filePlan.taken;
                        filePlan.roll.Hit(item.slot416,bytes,Crowd::serial.load(std::memory_order_relaxed));
                    }
                    guide.used+=bytes;
                    if(item.relocated)guide.reloc.used+=bytes;
                    if(now>item.slab->born+10500)early+=bytes;
                    guide.window.Set({at,item.witness,item.size,width},Crowd::serial.load(std::memory_order_relaxed),
                                     XsForecast::Fate::Consumed);
                    if(item.witness)guide.Add(at,item.size,width,item.witness);
                }
                if(width) MeshUploads::packed_highest=item.highest;
                auto* slab=item.slab;
                slab->used=now;
                slab->tick=scheduler.CurrentTick();
                ++hits;
                Crowd::Remember(slab,&item,item.tag,at,item.size,current,xsSlabLifetime);
                return {slab->buffer.get(),item.offset};
            }
            if(!width && bytes<=16384 && !Fresh(at,item.size,item.version))return {};
        }
        if(!allowed())return {};
        const bool learn=!pre && Crowd::Mode()=='O' && bytes>=16384 && bytes<=4_MB;
        // Place adjacent reads in coherent upload memory at aligned offsets.
        constexpr u64 alignment=256;
        const u32 room=XsExtent417::Space(bytes,width,rolling416);
        if(room>slab_bytes)return {};
        Slab* slab=nullptr;
        Slab* suffix=nullptr;
        // 2026-12-26 (memory audit): always, not only from 400 MiB on. A mesh below 16 KiB found room only in a block
        // younger than 185 ms, so every later one opened a new 8 MiB block: 432 MiB held for 169 MiB of meshes.
        const bool tight=!pre && !rolling416;
        unsigned reserved=0;
        for(auto it=slabs.rbegin();it!=slabs.rend();++it){
            if(pre){
                if((*it)->lease.until<=now)continue;
                ++reserved;
                if((*it)->rolling416!=rolling416)continue;
                if((*it)->tail+room<=slab_bytes){slab=it->get();break;}
            }else if(XsTail::Fits(now,(*it)->born,(*it)->used,(*it)->tail,bytes,slab_bytes,(*it)->lease.until)){
                slab=it->get();break;
            }else if(tight && (!suffix || suffix->tail<(*it)->tail) &&
                     XsMesh456::ActiveSuffix(now,(*it)->born,(*it)->used,(*it)->tail,
                                             room,slab_bytes,(*it)->lease.until,(*it)->rolling416)){
                // Only unused space after the aligned high-water mark, never holes.
                suffix=it->get();
            }
        }
        if(!slab && suffix){
            slab=suffix;
            suffixBytes456+=room;
            ++suffix456;
            if((suffix456 & (suffix456-1))==0)
                std::printf("XsMesh456 tick=%llu tails=%llu bytes=%llu\n",
                    (unsigned long long)now,(unsigned long long)suffix456,(unsigned long long)suffixBytes456);
        }
        if(!slab) {
            // Reuse only unbound, preallocated coherent uploads. Never
            // create a GPU resource on behalf of a speculative request.
            if(pre && (spares.size()<=3 || reserved>=(rolling416 ? limit421:10u) ||
                       slabs.size()*slab_bytes>=744_MB))return {};
            auto next=std::make_unique<Slab>();
            if(!spares.empty()) {
                next->buffer=std::move(spares.back());
                spares.pop_back();
                ++spare_hits;
                if((Crowd::Mode()=='G'||(Crowd::Mode()=='S'||Crowd::Mode()=='O'))) ++learning.leases;
            } else {
                const auto margin=slabs.size()*slab_bytes>=704_MB ? 640_MB : (slabs.size()*slab_bytes>=512_MB ? 480_MB : 320_MB);
                if(slabs.size()+retiring399.size()>=capacity/slab_bytes){++no_space;return {};}
                const auto usage456=BbProcessMemory::Get();
                const bool burst=XsMesh456::Burst(slabs.size()*slab_bytes,usage456.available_commit,
                                                  usage456.app_info_valid,!pre && !rolling416);
                if(usage456.available_commit<margin && !burst){
                    ++no_space;
                    return {};
                }
                const auto pre=alloc_us;
                next->buffer=NewSlab(instance);
                if((Crowd::Mode()=='G'||(Crowd::Mode()=='S'||Crowd::Mode()=='O'))) learning.formed+=alloc_us-pre;
                if(!next->buffer)return {};
                if(burst)std::printf("XsMesh456 tick=%llu burst=%llu live=%zu free=%llu\n",
                    (unsigned long long)now,(unsigned long long)++burst456,slabs.size()*(slab_bytes>>20),
                    (unsigned long long)(usage456.available_commit>>20));
                ++cold;
            }
            if(rolling416 && reserved>=13u){
                next->overflow421=true;
                ++filePlan.roll.extra421;
            }
            next->born=now;

            slab=next.get();
            slabs.emplace_back(std::move(next));
        }
        if(rolling416){
            slab->rolling416=true;
            slab->lease.until=now+4800;
        }else if(pre)slab->lease.Place(now);
        auto* dst=slab->buffer.get();
        const u32 offset=u32(slab->tail);
        const auto copy_start=ArenaClockUs();
        const bool split=Crowd::Mode()=='O' && !width && bytes>=16384;
        const bool fuse=Crowd::Mode()=='O' && width && bytes>=16384;
        if(learn)xs_stamp_clear();
        if(fuse)xs_mesh_begin(at,bytes);
        if(split)xs_mesh_begin(at,bytes);
        const u64 epoch=Watches<true>(at,bytes);
        const auto watched=(Crowd::Mode()=='G'||(Crowd::Mode()=='S'||Crowd::Mode()=='O'))?ArenaClockUs():0;
        slab->ranges.emplace_back(at,bytes);
        slab->used=now;
        slab->tick=scheduler.CurrentTick();
        slab->tail+=Common::AlignUp<u64>(room,alignment);
        auto* where=dst->mapped_data.data()+offset;
        u32 highest{};
        const bool packed=fuse && xs_index_span(at,where,bytes,width,&highest);
        if(fuse) {
            xs_mesh_end();
            XsIndex::tried.fetch_add(bytes,std::memory_order_relaxed);
            if(packed)XsIndex::fast.fetch_add(bytes,std::memory_order_relaxed);
        }
        if(packed){}
        else if(width==2)highest=CopyIndices<u16>(where,bytes,copy);
        else if(width==4)highest=CopyIndices<u32>(where,bytes,copy);
        else copy(where);
        if(split){SumWork(bytes);xs_mesh_end();}
        const auto finish=ArenaClockUs();
        if(watched && !pre)learning.Add(at,bytes,width,watched-copy_start,finish-watched);
        copy_us+=finish-copy_start;
        if(learn){
            auto stamp=xs_stamp_get();
            // The regular parallel copy path splits large inputs and may
            // have no single-span witness. Only a validated span can train.
            if(!stamp && bytes>=65536)stamp=xs_stamp_probe(at,bytes);
            if(!Fresh(at,bytes,epoch))return {};
            if(Load407::Mode() || Map405::Enabled() || Crowd::RawMode()=='t')
                filePlan.Observe(at,bytes,width,stamp,unsigned(Crowd::serial.load(std::memory_order_relaxed)));
            guide.Add(at,bytes,width,stamp);
        }else if(!Fresh(at,bytes,epoch))return {};
        auto stored=items.insert_or_assign(at,Item{slab,offset,bytes,epoch,width,highest,++next_tag,pre,hinted_stamp}).first;
        if(width && !pre) MeshUploads::packed_highest=highest;
        IndexVersions::Changed(at,bytes);
        ++fills;uploaded+=bytes;
        if(fills==1)std::puts("Mesh store: coherent read-only geometry active");
        Crowd::Remember(slab,&stored->second,stored->second.tag,at,bytes,epoch,xsSlabLifetime);
        return {dst,offset};
    }
    template<class Check,class Read>
    void Prepare(const Vulkan::Instance& instance,Vulkan::Scheduler& scheduler,Check safe,Read read){
        if(Crowd::Mode()!='O' || !Crowd::serial.load(std::memory_order_acquire))return;
        const unsigned frame=Crowd::serial.load(std::memory_order_relaxed)-1;
        const bool trace=Crowd::Measuring();
        // Executed after the draw pipe has drained. No competing work
        // touches the cache while an upload is prepared.
        if(Crowd::RawMode()=='t')xs_trace422(frame);
        atlas.Load(guide,trace);
        if(Load407::Mode())Load407::frame.store(frame,std::memory_order_relaxed);
        const auto volume=guide.Finish(frame,trace);
        if(Crowd::RawMode()=='t' && volume>=28_MB)
            std::printf("XsMapping f=%u distant=%u votes=%llu placed=%llu used=%llu\n",
                 frame,guide.distantGroups,(unsigned long long)guide.anchors,
                 (unsigned long long)(guide.placed>>10),(unsigned long long)(guide.used>>10));
        if(volume>=40_MB && Crowd::Mode()=='O')xs_pace_surge(frame);
        atlas.Update(guide,frame,volume,trace);
        guide.Stats(frame,trace);
        if(trace && (!(frame%512) || volume>=28_MB)){
            unsigned active=0;
            for(auto& slab:slabs)if(slab->lease.until>AuditCoarseMs())++active;
            std::printf("XsLease frame=%u active=%u extended=%llu matched=%llu discarded=%llu early=%llu used=%llu\n",
                        frame,active,extended,matched>>10,discarded>>10,early>>10,guide.used>>10);
        }
        xs_wave(frame,volume,trace);
        if((trace || Crowd::RawMode()=='t') && ((frame%128u)==0 || volume>8_MB))xs_warm_report(frame);
        auto& reloc=guide.reloc;
        const bool show=Crowd::RawMode()=='t';
        if(volume>=28_MB){
            if(show){
                using F=unsigned long long;
                std::printf("XsRelocate f=%u volume=%u groups=%u probes=%u hits=%u queued=%u prepared=%llu used=%llu cost=%llu peak=%llu slots=%u\n",
                       frame,unsigned(volume>>10),reloc.groups,reloc.attempts,reloc.found,reloc.offers,
                       F(reloc.placed>>10),F(reloc.used>>10),F(reloc.elapsed),F(reloc.maximum),
                       unsigned(spares.size()));
            }
            reloc.Stop();
        }
        if(Crowd::RawMode()=='t' || (Map405::Enabled() && !Load407::Mode()))filePlan.Report(frame,volume);
        if(!show && Load407::Mode()==2 && filePlan.taken && !filePlan.roll.noted420){
            std::printf("XsRolling420 active prepared=%u used=%u\n",filePlan.staged,filePlan.taken);
            filePlan.roll.noted420=true;
        }
        if(Load407::Mode())filePlan.roll.Report(frame,volume,show);
        if(Load407::Mode()==2){
            // Called only after drawing has completed on the cache owner.
            auto& queue=filePlan.roll;
            const auto started=ArenaClockUs();
            const unsigned pose=Map405::sample.load(std::memory_order_acquire);
            queue.Track(frame,pose,Map405::px.load(std::memory_order_relaxed),Map405::py.load(std::memory_order_relaxed),
                Map405::pz.load(std::memory_order_relaxed),Map405::fx.load(std::memory_order_relaxed),Map405::fz.load(std::memory_order_relaxed));
            bool placed=false;
            unsigned total424=0;
            using Reason=Map405::Outcome416;
            if(!queue.valid)++queue.skips[0];
            else if(volume>192_KB)++queue.skips[1];
            else if(spares.size()<7)++queue.skips[2];
            else if(slabs.size()*slab_bytes>=728_MB)++queue.skips[3];
            else{
                auto info=BbProcessMemory::Get();
                if(!info.app_info_valid || info.available_commit<504_MB)++queue.skips[4];
                else for(unsigned tries=0;tries<3;++tries){
                    if(tries && ArenaClockUs()-started>=100)break;
                    const auto priorPhase424=queue.phase;
                    auto candidate=queue.Choose(frame);
                    if(!queue.Current(candidate)){++queue.skips[5];continue;}
                    const auto& x=candidate.shape;
                    // Continuing is allowed only for a batch of small resident
                    // streams. Recheck pool bounds after every successful fill.
                    if(placed && (!queue.Fits424(x.bytes,total424) || spares.size()<7 ||
                                   slabs.size()*slab_bytes>=728_MB)){
                        queue.phase=priorPhase424;
                        break;
                    }
                    bool did424=false;
                    ++filePlan.planned;
                    if(x.at>=Max || x.bytes>Max-x.at){queue.Result(candidate,Reason::Unmapped);continue;}
                    const auto prior=items.find(x.at);
                    bool expand419=false;
                    if(prior!=items.end() && Fresh(x.at,prior->second.size,prior->second.version)){
                        const auto& old=prior->second;
                        // The old snapshot is kept live in its own slab through
                        // its GPU tick. Only the future lookup is redirected.
                        expand419=!x.width && !old.width && !old.speculative &&
                            old.size+16384<x.bytes && candidate.priority>=2600;
                        if(!expand419){queue.Result(candidate,Reason::InCache);continue;}
                    }
                    if(!safe(x.at,x.bytes)){queue.Result(candidate,Reason::Unmapped);continue;}
                    const auto witness=xs_stamp_probe(x.at,x.bytes);
                    if(!witness){
                        ++filePlan.busy;
                        if(x.bytes>=65536 && candidate.priority>=2900 && info.available_commit>=600_MB &&
                           queue.state[candidate.slot].attempts<3 && queue.Current(candidate)){
                            ++queue.probes419;
                            const auto sent=xs_cold419(x.at,x.bytes);
                            queue.pages419+=sent;
                        }
                        queue.Result(candidate,Reason::Busy);continue;
                    }
                    if(witness!=x.stamp){++filePlan.wrong;queue.Result(candidate,Reason::Stale);continue;}
                    if(ArenaClockUs()-started>185){queue.Result(candidate,Reason::TooSlow);break;}
                    if(!queue.Current(candidate)){queue.Result(candidate,Reason::Stale);break;}
                    const unsigned limit421=queue.Room421(candidate.priority,info.available_commit>>20,
                        (slabs.size()*slab_bytes)>>20,spares.size());
                    const auto result=Obtain(instance,scheduler,x.at,x.bytes,
                        [&]{return queue.Current(candidate) && safe(x.at,x.bytes);},
                        [&](u8* dst){read(x.at,dst,x.bytes);},x.width,x.stamp,true,limit421);
                    if(result.first){
                        auto it=items.find(x.at);
                        if(it!=items.end() && it->second.speculative){
                            it->second.map405=true;
                            it->second.slot416=candidate.slot;
                            it->second.expanded419=expand419;
                            if(it->second.slab->overflow421)queue.placed421+=x.bytes;
                            if(expand419){++queue.expanded419;queue.raised419+=x.bytes;}
                            ++filePlan.staged;filePlan.ready+=x.bytes;
                            queue.Result(candidate,Reason::Scheduled);
                            if(x.bytes<65536){
                                ++queue.small424;queue.staged424+=x.bytes;
                                if(placed)++queue.batches424;
                            }
                            total424+=x.bytes;
                            placed=did424=true;
                        }
                    }
                    if(!did424){++filePlan.dropped;queue.Result(candidate,Reason::Full);break;}
                    if(!Load407::Small424() || x.bytes>=65536 || total424>queue.Batch424-16384)break;
                }
            }
            filePlan.anchors407=queue.arrivals;
            const auto elapsed=ArenaClockUs()-started;
            filePlan.cost+=elapsed;queue.Account(elapsed);
            // Do not run another predictor after a successful upload batch.
            if(placed || elapsed>=135)return;
        }else if(Map405::Enabled() && volume<=65536 && guide.todo.empty() && !reloc.Pending(frame) &&
           spares.size()>=4 && slabs.size()*slab_bytes<736_MB){
            const auto start405=ArenaClockUs();
            XsForecast::Shape x{};
            if(filePlan.Next(frame,x)){
                ++filePlan.planned;
                auto app405=BbProcessMemory::Get();
                if(app405.app_info_valid && app405.available_commit>=680_MB &&
                   x.at<Max && x.bytes<=Max-x.at && items.find(x.at)==items.end() && safe(x.at,x.bytes)){
                    const auto h=xs_stamp_probe(x.at,x.bytes);
                    if(!h)++filePlan.busy;
                    else if(h!=x.stamp)++filePlan.wrong;
                    else if(ArenaClockUs()-start405<165){
                        const auto staged405=Obtain(instance,scheduler,x.at,x.bytes,
                            [&]{return safe(x.at,x.bytes);},[&](u8* dst405){read(x.at,dst405,x.bytes);},x.width,x.stamp);
                        if(staged405.first){
                            auto ready405=items.find(x.at);
                            if(ready405!=items.end() && ready405->second.speculative){
                                ready405->second.map405=true;
                                ++filePlan.staged;filePlan.ready+=x.bytes;
                            }
                        }else ++filePlan.dropped;
                    }
                }
            }
            filePlan.cost+=ArenaClockUs()-start405;
        }
        if((guide.todo.empty()&&!reloc.Pending(frame)) || volume>256*1024)return;
        auto app=BbProcessMemory::Get();
        if(!app.app_info_valid || app.available_commit<688_MB || spares.size()<3 ||
           slabs.size()*slab_bytes>=752_MB){++guide.blocked;return;}
        const auto t=ArenaClockUs();
        if(guide.todo.empty()){
            if(spares.size()<5 || app.available_commit<736_MB || slabs.size()*slab_bytes>=720_MB)return;
            const auto before=reloc.found;
            reloc.Advance(frame,[&](const XsForecast::Shape& key,unsigned step)->u64{
                if(key.at>=Max || step+key.bytes>Max-key.at ||
                   !safe(key.at,step+key.bytes))return 0;
                return xs_find_mesh_start(key.at,key.bytes,step,key.stamp);
            },[&](const XsForecast::Shape& x){
                if(x.at>=Max || x.bytes>Max-x.at || guide.todo.size()>=192 ||
                   !guide.window.Post(x,frame))return false;
                guide.todo.push_back({x,frame,0,true});
                ++guide.enqueued;
                return true;
            });
            const auto spent=ArenaClockUs()-t;
            reloc.elapsed+=spent;
            if(spent>reloc.maximum)reloc.maximum=spent;
            if(show && reloc.found!=before)
                std::printf("XsShift f=%u age=%u offers=%u probe_us=%u\n",
                    frame,frame-reloc.first,unsigned(guide.todo.size()),unsigned(spent));
            return;
        }
        using Fate=XsForecast::Fate;
        for(unsigned i=0;i<12 && !guide.todo.empty();++i){
            if(i && ArenaClockUs()-t>=180)break;
            const auto candidate=guide.todo.front();
            auto x=candidate.mesh;
            guide.todo.pop_front();++guide.tried;
            if(frame-candidate.start>550)continue;
            if(!x.Valid() || !x.stamp || x.at>=Max || x.bytes>Max-x.at){++guide.same;continue;}
            auto prior=items.find(x.at);
            if(prior!=items.end() && Fresh(x.at,prior->second.size,prior->second.version)){
                auto& item=prior->second;
                if(item.speculative && item.size==x.bytes && item.width==x.width && x.stamp==item.witness){
                    matched+=x.bytes;
                    if(item.slab->lease.Predict(AuditCoarseMs(),item,x))++extended;
                }
                guide.window.Set(x,frame,Fate::Existing);++guide.hot;continue;
            }
            if(!safe(x.at,x.bytes)){guide.window.Set(x,frame,Fate::Ineligible);++guide.same;continue;}
            const auto h=xs_stamp_probe(x.at,x.bytes);
            if(!h){
                if(candidate.tries<2)xs_warm_offer(x.at,x.bytes);
                guide.window.Defer(candidate,frame,Fate::Busy);++guide.missing;continue;
            }
            if(h!=x.stamp){guide.window.Set(x,frame,Fate::Conflict);++guide.changed;continue;}
            const auto staged=Obtain(instance,scheduler,x.at,x.bytes,[&]{return safe(x.at,x.bytes);},
                 [&](u8* dst){read(x.at,dst,x.bytes);},x.width,x.stamp);
            if(staged.first){
                guide.placed+=x.bytes;
                if(candidate.relocated){
                    reloc.placed+=x.bytes;
                    auto item=items.find(x.at);
                    if(item!=items.end())item->second.relocated=true;
                }
                if(candidate.tries)guide.window.borrowed+=x.bytes;
                guide.window.Set(x,frame,Fate::Placed);
                if(x.bytes>=512*1024)break;
            }else guide.window.Defer(candidate,frame,Fate::Rejected);
        }
        const u64 time=ArenaClockUs()-t;
        guide.work+=time;
        if(guide.peak<time)guide.peak=time;
    }
};
// The UWP engine has one active renderer. Extra (diagnostic) caches
// that coexist with it continue through the normal buffer path.
static std::unique_ptr<MeshStore> mesh_store;
static MeshStore* StoreFor(const BufferCache* owner) {
    return mesh_store && mesh_store->owner==owner ? mesh_store.get() : nullptr;
}

bool TouchMeshes(const BufferCache* cache,Vulkan::Scheduler& scheduler,Crowd::Ticket& group) {
    auto* store=StoreFor(cache);
    return store && store->Touch(scheduler,group);
}

static constexpr auto ARENA_USAGE =
    vk::BufferUsageFlagBits::eTransferSrc | vk::BufferUsageFlagBits::eTransferDst |
    vk::BufferUsageFlagBits::eUniformBuffer | vk::BufferUsageFlagBits::eStorageBuffer |
    vk::BufferUsageFlagBits::eIndexBuffer | vk::BufferUsageFlagBits::eVertexBuffer |
    vk::BufferUsageFlagBits::eIndirectBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress;

std::optional<u32> FindMemoryType(const vk::PhysicalDeviceMemoryProperties& properties,
                                  vk::MemoryPropertyFlags wanted, u32 memory_type_bits) {
    for (u32 i = 0; i < properties.memoryTypeCount; ++i) {
        if (((memory_type_bits >> i) & 1) == 0) {
            continue;
        }
        const auto flags = properties.memoryTypes[i].propertyFlags;
        if ((flags & wanted) == wanted) {
            return i;
        }
    }
    return std::nullopt;
}

BufferCache::BufferCache(const Vulkan::Instance& instance_, Vulkan::Scheduler& scheduler_,
                         Vulkan::Runtime& runtime_, AmdGpu::Liverpool* liverpool_,
                         TextureCache& texture_cache_, PageManager& tracker)
    : instance{instance_}, scheduler{scheduler_}, runtime{runtime_},
      staging_pool{runtime_.GetStagingPool()}, liverpool{liverpool_},
      memory{Core::Memory::Instance()}, texture_cache{texture_cache_},
      memory_tracker{std::make_unique<MemoryTracker>(tracker)},
      stream_buffer{instance, scheduler, MemoryType::Stream,
                    EmulatorSettings.IsCompactMemoryEnabled() ? 24_MB : STREAM_BUFFER_SIZE},
      gds_buffer{instance, 0, GDS_BUFFER_SIZE, MemoryType::Stream, "GDS Buffer"},
      null_buffer{instance, 0, 64_KB, MemoryType::DeviceLocal, "Null Buffer Binding"},
      memory_semaphore{instance} {
    const char* arena_mode = std::getenv("BB_BUFFER_ARENAS");
    sparse_buffers = instance.SupportsSparseBuffers() &&
                     !(arena_mode && std::string_view{arena_mode} == "dense");
    if (!sparse_buffers && !completed.owner && (instance.IsIntegrated() || std::getenv("XS_MAPPED_TEST")) &&
        EmulatorSettings.IsCompactMemoryEnabled() && EmulatorSettingsImpl::Flag("BB_MAPPED_RESULTS",true)) {
        completed.owner=&scheduler;
        Ready481::completion.attach(&this->scheduler,[this]{
#include "serve481.inc"
        });
        std::printf("XsMapped enabled=1 granularity=4096\n");
    }
    if (!mesh_store && !sparse_buffers && EmulatorSettings.IsCompactMemoryEnabled() &&
        EmulatorSettingsImpl::Flag("BB_MESH_STORE",false))
        mesh_store=std::make_unique<MeshStore>(this,tracker);
    if (!sparse_buffers && EmulatorSettingsImpl::Flag("BB_DENSE_GROWTH_PADDING", true)) // audit 2026-12-05: on
        dense_growth_padding_budget_bytes = u64(std::max(EmulatorSettingsImpl::Number("BB_DENSE_GROWTH_PADDING_MB", 48), 1L)) * 1_MB;
    if (!sparse_buffers) {
        arena_page_bits = EmulatorSettings.IsCompactMemoryEnabled() ? MIN_ARENA_PAGE_BITS : 24;
        LOG_INFO(Render, "Using conventional buffer arenas (sparse buffers unavailable or disabled)");
    }
    while (arena_page_bits > MIN_ARENA_PAGE_BITS &&
           (u64{2} << arena_page_bits) > instance.GetMaxBufferSize()) {
        --arena_page_bits;
    }
    arena_page_size = u64{1} << arena_page_bits;
    const vk::BufferCreateInfo probe_ci = {
        .flags = sparse_buffers
                     ? vk::BufferCreateFlagBits::eSparseBinding | vk::BufferCreateFlagBits::eSparseResidency
                     : vk::BufferCreateFlags{},
        .size = arena_page_size,
        .usage = ARENA_USAGE,
        .sharingMode = vk::SharingMode::eExclusive,
    };
    const auto device = instance.GetDevice();
    auto probe = Vulkan::Check<"create buffer arena alignment probe">(device.createBufferUnique(probe_ci));
    const auto reqs = device.getBufferMemoryRequirements(*probe);
    block_size = Common::AlignUp(std::max<u64>(reqs.alignment, MIN_BLOCK_SIZE), reqs.alignment);
    ASSERT_MSG(std::popcount(block_size) == 1, "Sparse block size {} is not a power of 2",
               block_size);
    block_shift = std::bit_width(block_size) - 1;
    // Keep at least one complete residency block per arena page, even on a
    // device whose allocation alignment exceeds the compact 64 KiB minimum.
    arena_page_bits = std::max<u64>(arena_page_bits, block_shift);
    arena_page_size = u64{1} << arena_page_bits;
    num_arena_pages = u64{1} << (ADDRESS_SPACE_BITS - arena_page_bits);
    address_space.resize(num_arena_pages);
    if (arena_page_bits != MAX_ARENA_PAGE_BITS) {
        LOG_INFO(Render_Vulkan, "Buffer arena pages of {} KiB (driver buffer limit {} MiB)",
                 arena_page_size >> 10, instance.GetMaxBufferSize() >> 20);
    }
    blocks_per_arena_page = arena_page_size / block_size;
    blocks_per_arena_page_shift = arena_page_bits - block_shift;
    arena_memory_type_index =
        FindMemoryType(instance.GetMemoryProperties(), vk::MemoryPropertyFlagBits::eDeviceLocal,
                       reqs.memoryTypeBits)
            .value();

    fault_manager = std::make_unique<FaultManager>(instance, scheduler, *this, block_shift,
                                                   blocks_per_arena_page * num_arena_pages);
    if (sparse_buffers || !EmulatorSettings.IsCompactMemoryEnabled() ||
        EmulatorSettings.IsDirectMemoryAccessEnabled()) {
        (void)GetBdaPageTableBuffer();
    }
    runtime.FillBuffer(&null_buffer, 0, null_buffer.SizeBytes(), 0);
    runtime.FillBuffer(fault_manager->GetFaultBuffer(), 0,
                       fault_manager->GetFaultBuffer()->SizeBytes(), 0);
    std::printf("Memory layout: arena page %llu KiB, resident block %u KiB, BDA table %llu MiB, stream %llu MiB, compact %u\n",
                (unsigned long long)(arena_page_size >> 10), block_size >> 10,
                (unsigned long long)(bda_pagetable_buffer ? bda_pagetable_buffer->SizeBytes() >> 20 : 0),
                (unsigned long long)(stream_buffer.SizeBytes() >> 20),
                unsigned(EmulatorSettings.IsCompactMemoryEnabled()));
}

BufferCache::~BufferCache() {
    Crowd::Resident::Forget();
    if(MapDense(&scheduler)){Ready481::completion.detach();Ready481::mail.invalidate();completed.Close();}
    if(StoreFor(this))mesh_store.reset();
}

Buffer* BufferCache::GetBdaPageTableBuffer() {
    if (bda_pagetable_buffer) return bda_pagetable_buffer.get();
    const u64 bytes = (blocks_per_arena_page * num_arena_pages) * sizeof(vk::DeviceAddress);
    bda_pagetable_buffer = std::make_unique<Buffer>(
        instance, 0, bytes, MemoryType::DeviceLocal, "BDA Page Table Buffer");
    runtime.FillBuffer(bda_pagetable_buffer.get(), 0, bytes, 0);
    // Compact dense mode can have populated/migrated/reclaimed arenas before
    // the first shader needs the table. Reconstruct only current cached ranges.
    if (!sparse_buffers) {
        for (const auto& arena : arenas) {
            if (address_space.Get(arena.cpu_addr >> arena_page_bits) != &arena) continue;
            boost::container::small_vector<Interval, 16> ranges;
            resident_ranges.ForEachInRange(arena.cpu_addr >> block_shift,
                (arena.cpu_addr + arena.SizeBytes()) >> block_shift,
                [&](const Backing& range) {
                    ranges.push_back({std::max(range.start, arena.cpu_addr >> block_shift),
                        std::min(range.end, (arena.cpu_addr + arena.SizeBytes()) >> block_shift)});
                });
            UpdateDensePageTable(&arena, ranges);
        }
    }
    std::printf("Memory: activated BDA page table, %llu MiB\n", (unsigned long long)(bytes >> 20));
    return bda_pagetable_buffer.get();
}

void BufferCache::ReportMemoryProfile() const {
    if (sparse_buffers) return;
    u64 active = 0, deferred = 0, cached = 0, count = 0;
    for (const auto& arena : arenas) {
        if (!arena.Handle()) continue;
        if (address_space.Get(arena.cpu_addr >> arena_page_bits) == &arena) {
            active += arena.SizeBytes();
            ++count;
        } else {
            deferred += arena.SizeBytes();
        }
    }
    for (const auto& range : resident_ranges) cached += (range.end - range.start) << block_shift;
    std::printf("Buffer cache: %llu active arenas, %llu MiB allocated, %llu MiB cached ranges, %llu MiB deferred; lookup %llu KiB\n",
                (unsigned long long)count, (unsigned long long)(active >> 20),
                (unsigned long long)(cached >> 20), (unsigned long long)(deferred >> 20),
                (unsigned long long)(address_space.AllocatedBytes() >> 10));
    if (dense_growth_padding_budget_bytes)
        std::printf("Arena growth padding: %llu KiB active/pending charge of %llu KiB\n",
            (unsigned long long)(dense_growth_padding_used_bytes >> 10),
            (unsigned long long)(dense_growth_padding_budget_bytes >> 10));
}

// One grace period per migration. A new migration invalidates the ticket
// even if an earlier GPU completion left the pending byte count unchanged.
struct RetirementGrace {
    const BufferCache* owner{};
    u64 submitted_ms{};
    bool Active(const BufferCache* cache, u64 now) const {
        return owner==cache && now-submitted_ms<33;
    }
};
static thread_local RetirementGrace retirement_grace;
static bool CanDeferLargeRetirement(u64 pending, bool valid, u64 available) {
    return valid && pending<=256_MB && available>=900_MB && pending<=available/4;
}
void BufferCache::LimitRetiredArenaMemory() {
    if(Ready481::completion.due(&scheduler))Ready481::completion.check();
    static const u64 limit=EmulatorSettingsImpl::Number("BB_ARENA_RETIRE_MB",0)*1_MB;
    if(!limit || pending_dense_copy_bytes<limit)return;
    const u64 before=pending_dense_copy_bytes;
    // audit 2026-12-05: the old arenas are destroyed by deferred operations once the GPU passes them, so a
    // submit is enough to start freeing them. Submit once per `limit` of new retirements; wait only when
    // more than BB_ARENA_RETIRE_HARD_MB is still held by the GPU (was a full wait at every 32 MiB).
    static const u64 hard = std::max<u64>(u64(EmulatorSettingsImpl::Number("BB_ARENA_RETIRE_HARD_MB", 128)) * 1_MB, limit);
    static u64 submitted_at = 0, submits = 0, waits = 0;
    if (submitted_at > before) submitted_at = before;
    static const bool adaptive=EmulatorSettingsImpl::Flag("BB_ARENA_RETIRE_HEADROOM",false)
                              && !std::getenv("BB_ARENA_RETIRE_HARD_MB");
    bool defer=false;
    u64 available=0;
    if (before<hard) {
        if (before < submitted_at + limit) return;
    } else if (adaptive && before<=256_MB) {
        if (retirement_grace.Active(this,ArenaClockMs())) return;
        // No second deferral if the original work has still not finished.
        if (retirement_grace.owner!=this) {
            const auto usage=BbProcessMemory::Get();
            available=usage.available_commit;
            defer=CanDeferLargeRetirement(before,usage.app_info_valid,available);
        }
    }
    BbFrameProfile::Scope drain_profile{BbFrameProfile::arena_drain_ns};
    if (BbFaultProfile::Enabled()) ++BbFrameProfile::arena_drains;
    const auto start=std::chrono::steady_clock::now();
    if (before < hard || defer) {
        // Bindings can still refer to an old arena while a draw is being built; this runs after the
        // draw/dispatch is recorded, as the Finish did.
        scheduler.Flush();
        scheduler.PopPendingOperations();
        submitted_at = before;
        if (defer) {
            retirement_grace={this,ArenaClockMs()};
            std::printf("Arena retirement: submitted %llu KiB with %llu MiB free, %llu KiB pending, %.2f ms; tick=%llu\n",
                (unsigned long long)(before>>10),(unsigned long long)(available>>20),
                (unsigned long long)(pending_dense_copy_bytes>>10),
                std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count(),
                (unsigned long long)BbProcessMemory::TickMilliseconds());
        }
        if ((++submits & 255) == 1)
            std::printf("Arena retirement: %llu submits without a wait, %llu waits; %llu KiB pending\n",
                (unsigned long long)submits, (unsigned long long)waits, (unsigned long long)(before >> 10));
        return;
    }
    retirement_grace={};
    scheduler.Finish();
    const auto finished=std::chrono::steady_clock::now();
    scheduler.PopPendingOperations();
    const u64 after_pop=CaptureBufferTiming() ? ArenaClockUs() : 0;
    staging_pool.ReclaimCompletedUploads();
    if (after_pop) std::printf("Hitch drain: begin_us=%llu finished_us=%llu popped_us=%llu released_us=%llu\n",
        (unsigned long long)std::chrono::duration_cast<std::chrono::microseconds>(start.time_since_epoch()).count(),
        (unsigned long long)std::chrono::duration_cast<std::chrono::microseconds>(finished.time_since_epoch()).count(),
        (unsigned long long)after_pop,(unsigned long long)ArenaClockUs());
    submitted_at = pending_dense_copy_bytes;
    ++waits;
    std::printf("Arena retirement: waited for %llu KiB of superseded GPU buffers; %llu KiB pending (%llu waits, %llu submits); finish %.2f ms, cleanup %.2f ms; tick=%llu\n",
        (unsigned long long)(before>>10),(unsigned long long)(pending_dense_copy_bytes>>10),
        (unsigned long long)waits, (unsigned long long)submits,
        std::chrono::duration<double,std::milli>(finished-start).count(),
        std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-finished).count(),
        (unsigned long long)BbProcessMemory::TickMilliseconds());
}
// audit 2026-12-05 (item 7): the scans walk a list of live arenas, rebuilt when an arena is added or reclaimed.
static std::vector<VideoCore::Buffer*> audit_live_arenas;
static size_t audit_live_size = SIZE_MAX;
static bool audit_live_dirty = true;
#define AUDIT_REFRESH_LIVE() do { if (audit_live_dirty || audit_live_size != arenas.size()) { audit_live_arenas.clear();\
    for (auto& audit_a : arenas) if (address_space.Get(audit_a.cpu_addr >> arena_page_bits) == &audit_a) audit_live_arenas.push_back(&audit_a);\
    audit_live_size = arenas.size(); audit_live_dirty = false; } } while (0)
static thread_local unsigned idleSliceLimit=0;
static u64 audit_reclaimed_arenas, audit_reclaimed_bytes; // audit 2026-12-05: summary instead of a line per arena
static std::mutex audit_unmapped_mutex;
static std::vector<std::pair<VAddr, u64>> audit_unmapped;
static void AuditReportReclaims(const char* why) {
    if (!audit_reclaimed_arenas) return;
    std::printf("Memory: reclaimed %llu cached GPU arenas, %llu MiB (%s)\n", (unsigned long long)audit_reclaimed_arenas,
                (unsigned long long)(audit_reclaimed_bytes >> 20), why);
    audit_reclaimed_arenas = audit_reclaimed_bytes = 0;
}

void BufferCache::ReclaimDenseArena(Buffer& arena) {
    Crowd::Resident::Forget();
    IndexVersions::Changed(arena.cpu_addr,arena.SizeBytes());
    const u64 first = arena.cpu_addr >> block_shift;
    const u64 end = (arena.cpu_addr + arena.SizeBytes()) >> block_shift;
    if (bda_pagetable_buffer) {
        runtime.FillBuffer(bda_pagetable_buffer.get(), first * sizeof(vk::DeviceAddress),
                           (end - first) * sizeof(vk::DeviceAddress), 0);
    }
    if (resident_ranges.Overlaps(first,end)) {
        IntervalList<Backing> retained;
        for (const auto& range : resident_ranges) {
            if (range.end <= first || range.start >= end) {
                retained.Add(range);
            } else {
                if (range.start < first) {
                    auto left = range;
                    left.end = first;
                    retained.Add(left);
                }
                if (range.end > end) {
                    auto right = range;
                    right.start = end;
                    right.offset += (end - range.start) << block_shift;
                    retained.Add(right);
                }
            }
        }
        resident_ranges = std::move(retained);
    }
    gpu_modified_ranges.Subtract(arena.cpu_addr, arena.SizeBytes());
    memory_tracker->UnmarkRegionAsGpuModified(arena.cpu_addr, arena.SizeBytes());
    memory_tracker->MarkRegionAsCpuModified(arena.cpu_addr, arena.SizeBytes());
    const u64 first_page = arena.cpu_addr >> arena_page_bits;
    const u64 end_page = (arena.cpu_addr + arena.SizeBytes()) >> arena_page_bits;
    for (u64 page = first_page; page < end_page; ++page) address_space.Set(page, nullptr);
    ++audit_reclaimed_arenas;
    audit_live_dirty = true;
    audit_reclaimed_bytes += arena.SizeBytes();
    // Match arena migration: queued draws retain the old Vulkan buffer until
    // their submission completes. The deque keeps the host Buffer pointer stable.
    scheduler.DeferOperation([this, old = &arena] {
        old->buffer.Destroy();
        ASSERT(dense_growth_padding_used_bytes >= old->arena_growth_padding_bytes);
        dense_growth_padding_used_bytes -= std::exchange(old->arena_growth_padding_bytes, 0);
    });
}

void BufferCache::ReleaseUnmappedArenas(VAddr address, u64 size) {
    Ready481::mail.invalidate();
    if(auto* store=StoreFor(this))store->Invalidate(address,size);
    if (sparse_buffers || !EmulatorSettings.IsCompactMemoryEnabled()) return;
    // audit 2026-12-05: called on the game thread that unmapped; the arena tables belong to the GPU thread.
    std::scoped_lock lock{audit_unmapped_mutex};
    audit_unmapped.emplace_back(address, size);
}

void BufferCache::AuditReleaseQueuedUnmaps() {
    std::vector<std::pair<VAddr, u64>> ranges;
    {
        std::scoped_lock lock{audit_unmapped_mutex};
        ranges.swap(audit_unmapped);
    }
    for (const auto& [address, size] : ranges) AuditReleaseUnmapped(address, size);
    AuditReportReclaims("unmapped");
}

void BufferCache::AuditReleaseUnmapped(VAddr address, u64 size) {
    AUDIT_REFRESH_LIVE();
    for (auto* audit_arena : audit_live_arenas) {
        auto& arena = *audit_arena;
        // A reclaimed/migrated arena can still have a deferred Vulkan handle.
        // Only the arena currently published in the address table is live.
        if (address_space.Get(arena.cpu_addr >> arena_page_bits) != &arena) continue;
        if (arena.cpu_addr >= address + size || arena.cpu_addr + arena.SizeBytes() <= address) continue;
        if (!memory->HasMappedMemoryExcept(arena.cpu_addr, arena.SizeBytes(), address, size))
            ReclaimDenseArena(arena);
    }
}

void BufferCache::CollectUnmappedArenas() {
    if (sparse_buffers || !EmulatorSettings.IsCompactMemoryEnabled()) return;
    AuditReleaseQueuedUnmaps();
    {
        static u64 last=0,previous=0;
        auto& queue=Ready481::mail;
        if(queue.posted.load(std::memory_order_relaxed)!=previous){
            const auto now=Ready481::now();
            if(now-last>1000000){
                last=now;previous=queue.posted.load();
                using P=unsigned long long;
                std::printf("XsReady481 at=%llu posted=%llu served=%llu fallback=%llu busy=%llu declines=%llu pendingChecks=%llu duringRecordingWait=%llu early_us=%llu worst_us=%llu\n",
                    P(BbProcessMemory::TickMilliseconds()),P(previous),P(queue.hit.load()),P(queue.fallback.load()),P(queue.busy.load()),
                    P(queue.declined.load()),P(queue.late.load()),P(Ready481::completion.inside.load()),P(queue.elapsed.load()),P(queue.worst.load()));
            }
        }
    }
    const u64 now = ArenaClockMs();
    audit_coarse_ms.store(now, std::memory_order_relaxed);
    if(auto* store=StoreFor(this)){
        store->Collect(scheduler,now,instance);
        if(!bda_pagetable_buffer)
            store->Prepare(instance,scheduler,[&](VAddr at,u32 n){
                return memory->IsValidGpuMapping(at,0) && memory->ClampRangeSize(at,n)==n &&
                       !IsRegionGpuModified(at,n) && !gpu_modified_ranges.Intersects(at,n);
            },[&](VAddr at,u8* dst,u32 n){memory->CopySparseMemory(at,dst,n);});
    }
    static const u64 threshold = EmulatorSettingsImpl::Number("BB_BUFFER_CLEAN_GC_MB", 0) * 1024ull * 1024;
    // When idle buffers from a large scene expire together we can otherwise
    // enqueue several hundred expensive Vulkan destructions in a single frame.
    // Continue a bounded scan across submissions. No pointer survives a call,
    // and an arena touched again after the scan began is no longer eligible.
    static thread_local XsSlice::Idle idleWork;
    if (!threshold || idleWork.started!=cold_gc_time_ms) idleWork={};
    if (threshold && (idleWork.left || now-cold_gc_time_ms>=250)) {
        const auto usage=BbProcessMemory::Get();
        const bool first=!idleWork.left;
        if (first) {
            cold_gc_time_ms=now;
            if (usage.private_bytes>=threshold)idleWork.Start(now);
        }
        if (idleWork.left) {
            static const u64 idle_ms=EmulatorSettingsImpl::Number("BB_BUFFER_CLEAN_IDLE_MS",2000);
            const auto cap=idleWork.Next(usage.app_info_valid,usage.available_commit,Crowd::Mode()=='O');
            const auto baseCount=audit_reclaimed_arenas;
            idleSliceLimit=cap.count;
            const auto bytes=CollectColdDenseArenas(idleWork.started,idle_ms,cap.bytes);
            idleSliceLimit=0;
            const unsigned count=unsigned(audit_reclaimed_arenas-baseCount);
            idleWork.Finish(cap,count,bytes);
            if(Crowd::Tracking() && bytes && (first || !idleWork.left || idleWork.calls%16==0))
                std::printf("XsSlice frame=%u count=%u cap=%u step=%u left=%llu private=%llu free=%llu\n",
                    Crowd::serial.load(),count,cap.count,idleWork.calls,idleWork.left>>10,
                    usage.private_bytes>>20,usage.available_commit>>20);
            if(first && EmulatorSettingsImpl::Flag("BB_BUFFER_WRITEBACK_GC",false))
                CollectColdWrittenArenas(now,idle_ms,128_MB);
            if (!idleWork.left) AuditReportReclaims("idle");
        }
    }
    // XStation 2026-12-28 (0.1.4.538): screen buffers that the game wiped at a load and did not use again. The GPU wrote
    // the zeros, so the buffer counted as the only copy and stayed for good (41 to 80 MiB). Zeros need no buffer: one
    // that was idle for 10 s is read through its mapping, 256 KiB per frame, and what it holds goes to the game's memory
    // as a read-back does: a chunk of zeros is only noted as blank (what the pager's file still had for it is out of
    // date), and up to 64 pages with something in them are written. Then the buffer goes; its next use makes it again.
    [&]() noexcept {
        struct State {
            Buffer* arena{};
            VAddr at{};
            u64 size{}, used{}, tick{}, offset{}, look_ms{}, count{}, bytes{}, returns{};
            u32 pulled{}, written{};
            std::vector<std::pair<VAddr, u64>> pages;    // not zero and not in the game's memory
            std::unordered_map<const Buffer*, u64> kept; // real data: the last use when it was looked at
            std::vector<std::array<u64, 3>> gone;        // address, size, time: seen again when the game uses it again
            std::unordered_map<VAddr, u32> again;        // came back within a minute: how often
        };
        static State w;
        static const bool on = [] { const char* v = std::getenv("BB_WIPED_RELEASE"); return !v || *v != '0'; }();
        if (!on || bda_pagetable_buffer || !MapDense(&scheduler)) return;
        static const u64 idle_ms = [] { // tests: a short time, so that buffers in use go and come back all the time
            const char* v = std::getenv("XS_WIPED_IDLE_MS"); const u64 n = v ? std::strtoull(v, nullptr, 10) : 0; return n ? n : u64(10000);
        }();
        // One that came back soon is one the game uses now and then: it stays 6, 36 and at most 60 times as long, so that
        // it is not made again every few seconds.
        const auto wait = [&](const Buffer& b) {
            u64 times = 1;
            for (const auto& [at, n] : w.again) if (at >= b.cpu_addr && at < b.cpu_addr + b.SizeBytes()) times = std::max<u64>(times, n == 1 ? 6 : n == 2 ? 36 : 60);
            return idle_ms * times;
        };
        using P = unsigned long long;
        if (!w.arena) {
            if (now < w.look_ms) return;
            w.look_ms = now + 500;
            std::erase_if(w.gone, [&](const auto& g) {
                if (!address_space.Get(g[0] >> arena_page_bits)) return false;
                if (now - g[2] < 6 * idle_ms && (w.again.size() < 256 || w.again.contains(g[0]))) ++w.again[g[0]];
                if (++w.returns <= 200) std::printf("XsWiped538 back at=%llx KiB=%llu after_ms=%llu returns=%llu\n", P(g[0]), P(g[1] >> 10), P(now - g[2]), P(w.returns));
                return true;
            });
            if (w.kept.size() > 512) w.kept.clear();
            AUDIT_REFRESH_LIVE();
            for (auto* p : audit_live_arenas) {
                if (p->SizeBytes() < 1_MB || !p->cpu_addr || !p->is_coherent || p->mem_type != MemoryType::HostCached ||
                    p->mapped_data.size() != p->SizeBytes() || address_space.Get(p->cpu_addr >> arena_page_bits) != p) continue;
                if (p->arena_last_use_ms > now || now - p->arena_last_use_ms < idle_ms) continue;
                if (const auto k = w.kept.find(p); k != w.kept.end() && k->second == p->arena_last_use_ms) continue;
                if (!gpu_modified_ranges.Intersects(p->cpu_addr, p->SizeBytes())) continue; // the idle collector's
                if (!w.again.empty() && now - p->arena_last_use_ms < wait(*p)) continue;
                w.arena = p; w.at = p->cpu_addr; w.size = p->SizeBytes(); w.used = p->arena_last_use_ms;
                w.tick = scheduler.CurrentTick(); w.offset = 0; w.pulled = w.written = 0; w.pages.clear();
                break;
            }
            return;
        }
        auto& a = *w.arena;
        if (address_space.Get(w.at >> arena_page_bits) != &a || a.cpu_addr != w.at || a.SizeBytes() != w.size || a.arena_last_use_ms != w.used) {
            w.arena = nullptr; // used, grown or gone meanwhile
            return;
        }
        if (!scheduler.IsFree(w.tick)) return; // everything recorded before it was picked has run on the GPU
        static std::array<u8, 64_KB> game;
        const u64 end = std::min<u64>(w.offset + 256_KB, w.size);
        const char* real = nullptr; // why the buffer stays
        const auto zero = [](const u8* p, u64 n) {
            u64 any = 0, v;
            while (n >= 64 && !any) {
                for (u32 k = 0; k < 64; k += 8) { std::memcpy(&v, p + k, 8); any |= v; }
                p += 64; n -= 64;
            }
            while (n--) any |= *p++;
            return !any;
        };
        gpu_modified_ranges.ForEachInRange(w.at + w.offset, end - w.offset, [&](VAddr x, VAddr y) {
            while (x < y && !real) {
                const VAddr stop = std::min<VAddr>(y, Common::AlignDown(x, 64_KB) + 64_KB);
                const u8* gpu = a.mapped_data.data() + (x - w.at);
                const bool blank = zero(gpu, stop - x);
                const int out = xs_blank_chunk538(x, blank && stop - x == 64_KB); // 1 blank, -1 in the pager's file, 0 in memory
                if (!(blank && out > 0)) {
                    if (out < 0 && ++w.pulled > 4) { real = "in the file"; break; }
                    memory->CopySparseMemory(x, game.data(), stop - x);
                    if (!std::memcmp(gpu, game.data(), stop - x)) {
                    } else if (blank) {
                        ++w.written; // the pager takes a chunk of zeros out by itself
                        if (!memory->TryWriteBacking(std::bit_cast<u8*>(x), gpu, stop - x)) real = "not writable";
                    } else for (u64 q = 0; q < stop - x && !real;) {
                        const u64 n = std::min<u64>(stop - x - q, 4_KB - ((x + q) & (4_KB - 1)));
                        if (std::memcmp(gpu + q, game.data() + q, n)) {
                            if (w.pages.size() < 64) w.pages.emplace_back(x + q, n);
                            else real = "real data";
                        }
                        q += n;
                    }
                }
                x = stop;
            }
        });
        w.offset = end;
        if (!real && w.offset < w.size) return;
        if (!real) for (const auto& [at, n] : w.pages)
            if (!memory->TryWriteBacking(std::bit_cast<u8*>(at), a.mapped_data.data() + (at - w.at), n)) real = "not writable";
        if (real) {
            w.kept[&a] = w.used;
            std::printf("XsWiped538 kept at=%llx KiB=%llu why=%s from_KiB=%llu pages=%zu\n", P(w.at), P(w.size >> 10), real, P(end >> 10), w.pages.size());
        } else {
            w.bytes += w.size;
            std::printf("XsWiped538 released at=%llx KiB=%llu pages=%zu written=%u idle_ms=%llu count=%llu total_KiB=%llu\n", P(w.at), P(w.size >> 10), w.pages.size(), w.written, P(now - w.used), P(++w.count), P(w.bytes >> 10));
            if (w.gone.size() == 64) w.gone.erase(w.gone.begin());
            w.gone.push_back({w.at, w.size, now});
            ReclaimDenseArena(a);
        }
        w.arena = nullptr;
        w.look_ms = now;
    }();
    static u32 submissions = 0;
    if (++submissions % 120 != 0) return;
    AUDIT_REFRESH_LIVE();
    for (auto* audit_arena : audit_live_arenas) {
        auto& arena = *audit_arena;
        if (address_space.Get(arena.cpu_addr >> arena_page_bits) != &arena) continue;
        if (!memory->HasMappedMemoryExcept(arena.cpu_addr, arena.SizeBytes()))
            ReclaimDenseArena(arena);
    }
    AuditReportReclaims("unmapped, periodic check");
}

u64 BufferCache::CollectColdDenseArenas(u64 now_ms, u64 idle_ms, u64 maximum_bytes) {
    // BDA shaders can access arenas without an explicit ObtainBuffer binding;
    // their last-use times are not tracked, so leave that mode untouched.
    if (sparse_buffers || bda_pagetable_buffer) return 0;
    u64 reclaimed = 0;
    const u64 tick=ArenaClockUs();
    std::vector<Buffer*> retiring;
    std::vector<XsRelease::Cut> cuts;
    AUDIT_REFRESH_LIVE();
    for (auto* audit_arena : audit_live_arenas) {
        auto& arena = *audit_arena;
        if (address_space.Get(arena.cpu_addr >> arena_page_bits) != &arena) continue;
        if (arena.arena_last_use_ms > now_ms || now_ms - arena.arena_last_use_ms < idle_ms) continue;
        // Never discard the sole authoritative copy of shader-written data.
        if (gpu_modified_ranges.Intersects(arena.cpu_addr, arena.SizeBytes()) ||
            memory_tracker->IsRegionGpuModified(arena.cpu_addr, arena.SizeBytes())) continue;
        reclaimed += arena.SizeBytes();
        retiring.push_back(&arena);
        cuts.push_back({arena.cpu_addr>>block_shift,
                        (arena.cpu_addr+arena.SizeBytes())>>block_shift});
        if (reclaimed >= maximum_bytes || (idleSliceLimit && retiring.size()>=idleSliceLimit)) break;
    }
    if (retiring.empty()) return 0;
    // Only the cache owner can retire these distinct live arenas. Apply all
    // resident-list edits together, preserving the original retirement order
    // for invalidation, CPU/GPU tracking, address-space updates and fences.
    const auto before=resident_ranges.Size();
    const u64 selected=ArenaClockUs();
    XsRelease::Remove(resident_ranges,cuts,block_shift);
    const u64 removed=ArenaClockUs();
    for (auto* target : retiring) ReclaimDenseArena(*target);
    const u64 done=ArenaClockUs();
    if (Crowd::Tracking() && (done-tick>=600 || retiring.size()>=12))
        std::printf("XsTrim count=%zu kb=%llu before=%zu after=%zu scan=%llu cuts=%llu retire=%llu us=%llu\n",
                    retiring.size(),reclaimed>>10,before,resident_ranges.Size(),
                    selected-tick,removed-selected,done-removed,done-tick);
    return reclaimed;
}

u64 BufferCache::CollectColdWrittenArenas(u64 now_ms,u64 idle_ms,u64 maximum_bytes) {
    if(sparse_buffers || bda_pagetable_buffer)return 0;
    u64 reclaimed=0,written=0,downloads=0;
    AUDIT_REFRESH_LIVE();
    for(auto* audit_arena:audit_live_arenas) {
        auto& arena=*audit_arena;
        if(downloads>=4)break; // audit 2026-12-05: each download below is a full GPU wait
        if(address_space.Get(arena.cpu_addr>>arena_page_bits)!=&arena || arena.SizeBytes()<2_MB)continue;
        if(arena.arena_last_use_ms>now_ms || now_ms-arena.arena_last_use_ms<idle_ms)continue;
        u64 dirty=0;
        gpu_modified_ranges.ForEachInRange(arena.cpu_addr,arena.SizeBytes(),[&](VAddr start,VAddr end){dirty+=end-start;});
        // Preserve the small GPU-written islands rather than retaining a much
        // larger migrated arena forever. Bound both readback and CPU growth.
        if(!dirty || dirty>256_KB || dirty>arena.SizeBytes()/8)continue;
        ++downloads;
        DownloadMemory(&arena,arena.cpu_addr,arena.SizeBytes());
        if(gpu_modified_ranges.Intersects(arena.cpu_addr,arena.SizeBytes()) ||
            memory_tracker->IsRegionGpuModified(arena.cpu_addr,arena.SizeBytes()))continue;
        written+=dirty;reclaimed+=arena.SizeBytes();
        ReclaimDenseArena(arena);
        if(reclaimed>=maximum_bytes)break;
    }
    if(reclaimed) {
        // This is called at a submission boundary, after all bindings were
        // consumed. Complete queued readers before destroying the old arenas.
        // audit 2026-12-05: the arenas are destroyed by deferred operations after the GPU; a submit is enough.
        scheduler.Flush();scheduler.PopPendingOperations();
        std::printf("Cold buffer writeback: preserved %llu KiB of GPU-written data; released %llu KiB of cached arenas\n",
            (unsigned long long)(written>>10),(unsigned long long)(reclaimed>>10));
    }
    return reclaimed;
}

void BufferCache::InvalidateMemory(VAddr device_addr, u64 size, bool assume_locks) {
    if(auto* store=StoreFor(this))store->Invalidate(device_addr,size);
    memory_tracker->InvalidateRegion(device_addr, size, [this, device_addr, size, assume_locks] {
        ReadMemory(device_addr, size, true, assume_locks);
    });
}

// bbport: the game fills its per-frame buffers (constants, skinning output) sequentially and
// every 4 KiB page cost a protection fault (~110k/s in Hunter's Nightmare, a fifth of each
// render worker's time in the kernel). A fault unprotects the aligned window around it instead;
// pages marked CPU-modified without being written only cost an upload when bound.
// Item: context = BufferCache, source = guest address, destination = host pointer, size,
// extra = the Buffer whose mapping holds the destination (flushed after the copy).
void BufferCache::RunGuestCopy(const BbCopy::Item& item) {
    auto* cache = static_cast<BufferCache*>(item.context);
    auto* dst = reinterpret_cast<u8*>(item.destination);
    cache->memory->CopySparseMemory(item.source, dst, item.size);
    auto* buffer = reinterpret_cast<Buffer*>(item.extra);
    buffer->Flush(dst - buffer->mapped_data.data(), item.size);
}

// Small guest copies run on the recording thread (it spins for work: no wakeup, and it is
// idle most of the time); PoolSmallCopies (toggle 524288) batches them for the copy threads.
void BufferCache::SmallGuestCopy(const BbCopy::Item& item) {
    if (scheduler.IsRecordingDeferred() && !BbToggle::Disabled(BbToggle::PoolSmallCopies)) {
        scheduler.RecordHostCopy([item] { item.run(item); });
        return;
    }
    BbCopy::QueueCopy(item);
}

void BufferCache::ExtendWriteFault(VAddr device_addr) {
    static const u64 window = [] {
        const char* env = std::getenv("BB_FAULT_WINDOW");
        const u64 kib = env ? std::strtoull(env, nullptr, 10) : 256;
        return std::bit_ceil(std::clamp<u64>(kib, 4, 1024)) * 1024;
    }();
    if (window <= TRACKER_BYTES_PER_PAGE || BbToggle::Disabled(BbToggle::FaultWindow)) {
        return;
    }
    memory_tracker->ExtendWriteFault(Common::AlignDown(device_addr, window), window);
}

void BufferCache::ReadMemory(VAddr device_addr, u64 size, bool is_write, bool assume_locks) {
    const auto submitted479=Route478::us();
    const auto flush_request = [this, device_addr, size, is_write, assume_locks, submitted479] {
        Read479::Sample sample;
        Read479::Link isolate{nullptr};
        const auto frame479=Crowd::serial.load(std::memory_order_relaxed);
        sample.flags=(is_write?Read479::Write:0u)|(assume_locks?Read479::Inline:0u);
        const u32 first_block = device_addr >> block_shift;
        const u32 last_block = (device_addr + size - 1) >> block_shift;
        arena_call={device_addr,size,is_write,false,'r'};
        const auto* arena = GetArena(first_block, last_block);

        // GPU-modified ranges come as many small scattered islands,
        // so the download is widened to a window around the request
        constexpr u64 WindowSize = 512_KB;
        const VAddr arena_end = arena->cpu_addr + arena->size_bytes;
        const VAddr window_start =
            std::max<VAddr>(Common::AlignDown(device_addr, WindowSize), arena->cpu_addr);
        const VAddr window_end = std::min<VAddr>(
            std::max<VAddr>(window_start + WindowSize, device_addr + size), arena_end);
        XsReadWindow::Range wanted{window_start,window_end};
        static_assert(TRACKER_BYTES_PER_PAGE==XsPage400::Page);
        if(MapDense(&scheduler))completed.Poll();
        const bool checked479=Crowd::Mode()=='O' && completed.checked>=4 && !completed.invalid && MapDense(&scheduler) &&
           arena->cpu_addr && arena->is_coherent && arena->mem_type==MemoryType::HostCached &&
           arena->mapped_data.size()==arena->SizeBytes() && size && size<=64_KB;
        if(checked479){
            const auto current=scheduler.CurrentTick();
            const auto latest=[&](u64 lhs,u64 rhs){
                u64 value=0;
                gpu_modified_ranges.ForEachInRange(lhs,rhs-lhs,[&](u64 x,u64 y){
                    if(y>x)value=std::max(value,completed.Last(x,y-x));
                });
                return value;
            };
            wanted=XsPage400::Select(wanted,device_addr,size,current,latest,
                            [&](u64 fence){return scheduler.IsFree(fence);});
            if(wanted.z-wanted.a<window_end-window_start){
                ++completed.limited;
                if(completed.limited<=16)
                    std::printf("XsDemand tick=%llu actual=%llu need=%llu prior=%llu write=%u\n",
                       (unsigned long long)BbProcessMemory::TickMilliseconds(),(unsigned long long)size,
                       (unsigned long long)(wanted.z-wanted.a),(unsigned long long)(window_end-window_start),unsigned(is_write));
            }
            if(Crowd::Route() && wanted.z-wanted.a<window_end-window_start){
                using P=unsigned long long;
                std::printf("XsNarrow frame=%u demand=%llu width=%llu prior=%llu age=%llu other=%llu\n",
                   unsigned(Crowd::serial.load(std::memory_order_relaxed)),P(size),P(wanted.z-wanted.a),
                   P(window_end-window_start),P(current-latest(wanted.a,wanted.z)),P(current-latest(window_start,window_end)));
            }
        }
        const Read479::Range window{wanted.a,wanted.z};
        auto remaining=window;
        const bool eligible=checked479 && !assume_locks && window.valid() &&
           window.a>=arena->cpu_addr && window.z<=arena_end &&
           device_addr>=window.a && device_addr<window.z && size<=window.z-device_addr &&
           arena->Handle();
        if(eligible){
            sample.flags|=Read479::Eligible;
            Read479::history.begin({this,(uintptr_t)static_cast<VkBuffer>(arena->Handle()),
                                    arena->cpu_addr,arena->SizeBytes(),frame479},sample.start);
            const auto result=Read479::history.reduce(window,[&](Read479::Range edge) {
                return !memory_tracker->IsRegionGpuModified(edge.a,edge.size()) &&
                       !gpu_modified_ranges.Intersects(edge.a,edge.size());
            });
            if(result.touched)sample.flags|=Read479::Hit;
            if(result.dirty)sample.flags|=Read479::Dirty;
            remaining=result.rest;
        }
        sample.lookup=Route478::us()-sample.start;
        if(remaining.a<remaining.z){
            Read479::Link scope{&sample};
            DownloadMemory(arena,remaining.a,remaining.size());
        }
        // Only a successful real transfer establishes coverage. A clean
        // window or a predicted result cannot seed a new observation.
        if(eligible && sample.bytes && !(sample.flags&(Read479::Failed|Read479::Predicted)) &&
           !completed.invalid && (sample.flags&(Read479::Direct|Read479::Staged)))
            Read479::history.remember(window);
        if (is_write) {
            memory_tracker->MarkRegionAsCpuModified(device_addr, size);
        }
        sample.emit(submitted479,frame479,device_addr,size,window,window.size()-remaining.size());
    };
    if (assume_locks) {
        flush_request();
    } else {
        // Keep the original queue callback as the backstop. A successful
        // handoff leaves a no-op in its place, with no reference to the caller's stack.
        if(auto request=Ready481::mail.post(this,device_addr,size,is_write,false)){
            liverpool->SendCommand<false>([request,flush_request]{
                Ready481::mail.finish(request,flush_request);
            });
            Ready481::mail.arm(request);
            request->done.acquire();
        }else{
            liverpool->SendCommand<true>(std::move(flush_request));
        }
    }
}

void BufferCache::DownloadMemory(const Buffer* arena, VAddr device_addr, u64 size) {
    auto* const record479=Read479::active;
    Read479::Link isolate479{nullptr};
    boost::container::small_vector<vk::BufferCopy, 1> copies;
    u64 total_size_bytes = 0;
    const VAddr arena_base = arena->cpu_addr;
    memory_tracker->ForEachDownloadRange<false>(device_addr, size, [&](u64 address, u64 size) {
        const auto add_download = [&](VAddr start, VAddr end) {
            const u64 new_offset = start - arena_base;
            const u64 new_size = end - start;
            if(record479){
                ++record479->slices;
                record479->bytes+=new_size;
                if(Read479::append(copies,total_size_bytes,new_offset,new_size,arena->SizeBytes(),
                                   (record479->flags&Read479::Eligible)!=0)){
                    ++record479->joined;
                    return;
                }
            }
            copies.push_back(vk::BufferCopy{
                .srcOffset = new_offset,
                .dstOffset = total_size_bytes,
                .size = new_size,
            });
            // Align up to avoid cache conflicts
            constexpr u64 align = 64ULL;
            constexpr u64 mask = ~(align - 1ULL);
            total_size_bytes += (new_size + align - 1) & mask;
        };
        gpu_modified_ranges.ForEachInRange(address, size, add_download);
        gpu_modified_ranges.Subtract(address, size);
    });
    if (total_size_bytes == 0) {
        return;
    }
    const bool mapped=MapDense(&scheduler) && arena_base && arena->is_coherent &&
        arena->mem_type==MemoryType::HostCached && arena->mapped_data.size()==arena->SizeBytes();
    u64 last=0;
    if(mapped) for(const auto& r:copies)
        last=std::max(last,completed.Last(arena_base+r.srcOffset,r.size));
    const auto current=scheduler.CurrentTick();
    const auto before=ArenaClockUs();
    const auto report=[&](bool fast) {
        const auto us=ArenaClockUs()-before;
        if(us>=12000 && mapped && arena_call.kind=='r' && arena_call.bytes &&
           arena_call.addr>=device_addr && arena_call.addr-device_addr<size &&
           arena_call.bytes<=size-(arena_call.addr-device_addr)){
            const u64 page=Common::AlignDown(arena_call.addr,TRACKER_BYTES_PER_PAGE);
            const u64 end=Common::AlignUp(arena_call.addr+arena_call.bytes,TRACKER_BYTES_PER_PAGE);
            u64 covered=0,writer=0;
            for(const auto& c:copies){
                const u64 first=std::max<u64>(page,arena_base+c.srcOffset);
                const u64 stop=std::min<u64>(end,arena_base+c.srcOffset+c.size);
                if(first>=stop)continue;
                covered+=stop-first;
                writer=std::max(writer,completed.Last(first,stop-first));
            }
            using T=unsigned long long;
            std::printf("XsNeed402 tick=%llu span=%llu page_bytes=%llu covered=%llu writer=%llu age=%llu wait=%llu write=%u\n",
                 T(BbProcessMemory::TickMilliseconds()),T(arena_call.bytes),T(end-page),T(covered),
                 T(writer && writer<=current?current-writer:99999),
                 T(last && last<=current?current-last:99999),T(us),unsigned(arena_call.write));
        }
        if(us>=12000 || ((completed.direct+completed.staged)%64)==1)
            std::printf("XsResult tick=%llu mapped=%d fast=%d age=%llu K=%llu time=%llu direct=%llu staged=%llu checked=%llu invalid=%llu write=%u\n",
                (unsigned long long)BbProcessMemory::TickMilliseconds(),int(mapped),int(fast),
                (unsigned long long)(last && last<=current?current-last:99999),
                (unsigned long long)((total_size_bytes+1023)/1024),(unsigned long long)us,
                (unsigned long long)completed.direct,(unsigned long long)completed.staged,
                (unsigned long long)completed.checked,(unsigned long long)completed.invalid,unsigned(arena_call.write));
    };
    // 0.1.4.425: when every unfinished writer of these ranges is a copy-shader dispatch whose
    // sources were kept, the result is known without the GPU (read425.h).
    static thread_local Read425::Result guess425;
    guess425.valid = false;
    bool waiting425 = false;
    if (Read425::Active()) {
        waiting425 = !last || last >= current || !scheduler.IsFree(last);
        // Guest memory changes below: the kept sources are read first.
        Read425::Settle();
        if (mapped && (waiting425 || Read425::Setting() == 1)) {
            guess425.ranges.clear();
            for (const auto& r : copies)
                guess425.ranges.push_back({arena_base + r.srcOffset, r.size, r.dstOffset});
            Read425::Predict(guess425, arena->mapped_data.data(), arena_base, arena->SizeBytes(),
                             current, [&](u64 tick) { return scheduler.IsFree(tick); });
            if (guess425.valid && Read425::Setting() == 2) {
                // An upload recorded in this submission may not have read its pages yet.
                if(record479)record479->flags|=Read479::Predicted;
                if (guess425.fresh) scheduler.WaitHostCopies();
                for (const auto& r : guess425.ranges)
                    memory->TryWriteBacking(std::bit_cast<u8*>(r.address),
                                            guess425.bytes.data() + r.offset, r.size);
                memory_tracker->UnmarkRegionAsGpuModified(device_addr, size);
                Read425::Used(guess425, BbProcessMemory::TickMilliseconds(), ArenaClockUs() - before);
                return;
            }
            if (!guess425.valid)
                Read425::Missed(guess425, BbProcessMemory::TickMilliseconds(), waiting425);
        }
    }
    // Read only submitted, host-visible writes. Keep the staging path for
    // pending writers, noncoherent heaps, and periodic byte comparisons.
    if(MapDense(&scheduler))completed.Poll();
    const auto credit=completed.compare390.saved;
    const auto decision390=completed.compare390.Plan(
        Crowd::Mode()=='O',mapped,completed.invalid!=0,last,current,
        completed.direct+completed.staged,completed.checked);
    const bool prior=decision390.prior;
    const bool verify=decision390.compare;
    if(Crowd::Route() && (credit!=completed.compare390.saved || (verify && !prior))) {
        using T=unsigned long long;
        std::printf("XsCompare f=%u mandatory=%llu reused=%llu checked=%llu invalid=%llu distance=%llu ready=%d\n",
         unsigned(Crowd::serial.load(std::memory_order_relaxed)),
         T(completed.compare390.late),T(completed.compare390.saved),T(completed.checked),
         T(completed.invalid),T(current-last),int(prior && scheduler.IsFree(last)));
    }
    bool deferred400=false;
    // Keep the first two synchronous byte comparisons, verify every real
    // drain, and retain the validation rate for reads of older results.
    // Only a coherent, complete, already-signalled writer can qualify.
    if(prior && verify && Crowd::Mode()=='O' && completed.checked>=2 &&
       !completed.invalid && total_size_bytes<=512_KB && scheduler.IsFree(last)){
        if(!completed.proof && BbProcessMemory::Get().available_commit>=480_MB){
            auto p=std::make_shared<Verify400>();
            p->download=std::make_unique<Buffer>(instance,0,512_KB,MemoryType::HostCached,"Mapped result validation");
            if(p->download->is_coherent && p->download->mapped_data.size()==512_KB)
                completed.proof=std::move(p);
        }
        auto p=completed.proof;
        if(p && p->state.load(std::memory_order_acquire)==0){
            p->ranges.assign(copies.begin(),copies.end());
            p->original.resize(total_size_bytes);
            for(const auto& r:p->ranges)
                std::memcpy(p->original.data()+r.dstOffset,arena->mapped_data.data()+r.srcOffset,r.size);
            p->state.store(1,std::memory_order_release);
            runtime.CopyBuffer(arena,p->download.get(),copies);
            scheduler.DeferOperation([p]{p->Finish();});
            ++completed.delayed;
            deferred400=true;
        }
    }
    if(prior && (!verify || deferred400)) {
        const auto wait479=Route478::us();
        scheduler.Wait(last);
        const auto copy479=Route478::us();
        for (const auto& r:copies) {
            const bool ok=memory->TryWriteBacking(std::bit_cast<u8*>(arena_base+r.srcOffset),
                                    deferred400 ? completed.proof->original.data()+r.dstOffset :
                                        arena->mapped_data.data()+r.srcOffset,r.size);
            if(record479)record479->write(ok);
        }
        const auto release479=Route478::us();
        memory_tracker->UnmarkRegionAsGpuModified(device_addr,size);
        if(record479){
            record479->flags|=Read479::Direct|(verify?Read479::Verified:0u);
            record479->wait=copy479-wait479;
            record479->copy=release479-copy479;
            record479->release=Route478::us()-release479;
        }
        ++completed.direct;
        Read425::Compare(guess425, arena->mapped_data.data(), arena_base,
                         BbProcessMemory::TickMilliseconds(), ArenaClockUs() - before, waiting425);
        report(true);
        return;
    }
    const auto download = staging_pool.Request(total_size_bytes, VideoCore::MemoryType::HostCached);
    for (auto& copy : copies) {
        copy.dstOffset += download.offset;
    }
    runtime.CopyBuffer(arena, download.buffer, copies);
    const auto wait479=Route478::us();
    scheduler.Finish();
    if(record479)record479->wait=Route478::us()-wait479;

    download.buffer->Invalidate(download.offset, download.size);
    if (verify) {
        for(const auto& r:copies)
            if (std::memcmp(arena->mapped_data.data()+r.srcOffset,
                            download.mapped+(r.dstOffset-download.offset),r.size))
                ++completed.invalid;
        ++completed.checked;
    }
    ++completed.staged;
    Read425::Compare(guess425, arena->mapped_data.data(), arena_base,
                     BbProcessMemory::TickMilliseconds(), ArenaClockUs() - before, waiting425);
    report(false);
    const auto copy479=Route478::us();
    for (const auto& copy : copies) {
        auto* dst_addr = std::bit_cast<u8*>(arena_base + copy.srcOffset);
        const bool ok=memory->TryWriteBacking(dst_addr, download.mapped + (copy.dstOffset - download.offset),
                                copy.size);
        if(record479)record479->write(ok);
    }
    const auto release479=Route478::us();
    memory_tracker->UnmarkRegionAsGpuModified(device_addr, size);
    if(record479){
        record479->flags|=Read479::Staged|(verify?Read479::Verified:0u);
        record479->copy=release479-copy479;
        record479->release=Route478::us()-release479;
    }
}

namespace {
// bbport: BB_BUFFER_STATS=1 â€” how buffer bindings reach the GPU, by guest region (256 MiB),
// printed every 5 s: small read-only copies into the stream buffer, arena bindings, and the
// bytes those re-upload after CPU writes. Input for engine-level short paths.
struct BufferStats {
    struct Region {
        u64 stream_count{}, stream_bytes{}, arena_count{}, arena_bytes{}, upload_bytes{};
    };
    std::map<u64, Region> regions;
    /// Hot window: frame of the last binding per 64 KiB block, and the distribution of the
    /// frames between uses (1, 2, 3, 4, 5-8, 9-16, 17+): the ring's reuse distance.
    std::unordered_map<u64, u64> last_use;
    std::array<u64, 7> reuse{};
    std::chrono::steady_clock::time_point window = std::chrono::steady_clock::now();
    u64 calls = 0;
};
/// 256 MiB regions; 1 MiB inside the hot 0x104xxxxxxx window (the engine's frame data).
BufferStats& Stats();
void NoteHotUse(VAddr address, u32 size) {
    if ((address >> 28) != 0x104) {
        return;
    }
    auto& st = Stats();
    const u64 frame = BbStats::gpu_frames.load(std::memory_order_relaxed);
    for (u64 block = address >> 16; block <= (address + size - 1) >> 16; ++block) {
        auto [it, inserted] = st.last_use.try_emplace(block, frame);
        if (!inserted && it->second != frame) {
            const u64 d = frame - it->second;
            ++st.reuse[d <= 4 ? d - 1 : d <= 8 ? 4 : d <= 16 ? 5 : 6];
            it->second = frame;
        }
    }
}
u64 RegionKey(VAddr address) {
    return (address >> 28) == 0x104 ? (address >> 20) | (1ull << 40) : address >> 28;
}
bool BufferStatsEnabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("BB_BUFFER_STATS");
        return value && value[0] == '1';
    }();
    return enabled;
}
BufferStats& Stats() {
    static BufferStats stats;
    return stats;
}
void PrintBufferStats() {
    auto& st = Stats();
    if ((++st.calls & 4095) != 0) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(now - st.window).count();
    if (seconds < 5.0) {
        return;
    }
    std::printf("Buffer stats (%.1f s, per second): region, stream copies/bytes, arena bindings, "
                "re-uploaded bytes\n", seconds);
    std::printf("  hot window reuse distance in frames (1,2,3,4,5-8,9-16,17+): %llu %llu %llu %llu "
                "%llu %llu %llu\n",
                (unsigned long long)st.reuse[0], (unsigned long long)st.reuse[1],
                (unsigned long long)st.reuse[2], (unsigned long long)st.reuse[3],
                (unsigned long long)st.reuse[4], (unsigned long long)st.reuse[5],
                (unsigned long long)st.reuse[6]);
    st.reuse = {};
    for (const auto& [region, r] : st.regions) {
        const u64 base = (region >> 40) ? (region & ((1ull << 40) - 1)) << 20 : region << 28;
        if ((region >> 40) && r.stream_bytes + r.upload_bytes < 1e6 * seconds) {
            continue; // quiet MiB of the hot window
        }
        std::printf("  %#012llx: %8.0f copies %8.2f MB, %8.0f arena %8.2f MB bound, %8.2f MB uploads\n",
                    static_cast<unsigned long long>(base), r.stream_count / seconds,
                    r.stream_bytes / seconds / 1e6, r.arena_count / seconds,
                    r.arena_bytes / seconds / 1e6,
                    r.upload_bytes / seconds / 1e6);
    }
    st.regions.clear();
    st.window = now;
}
} // namespace

std::pair<const Buffer*, u64> BufferCache::ObtainBuffer(VAddr device_addr, u32 size,
                                                        bool is_written, bool is_texel_buffer) {
    const bool stats = BufferStatsEnabled();
    if (stats) {
        PrintBufferStats();
        NoteHotUse(device_addr, size);
    }
    // For read-only buffers use device local stream buffer to reduce renderpass breaks.
    const bool retain_index=MeshUploads::input=='I';
    if (auto* store=StoreFor(this)) {
        if (is_written || is_texel_buffer) store->Invalidate(device_addr,size);
        else if (!bda_pagetable_buffer && (retain_index ||
                  (MeshUploads::input=='v' && MeshUploads::held_index && (size>STREAM_THRESHOLD ||
                     (size>=256 && Crowd::recording && Crowd::recording->count>=1 &&
                      MeshUploads::packed_highest!=~u64{0} && Crowd::Test(32768)))))) {
            const auto packed=store->Obtain(instance,scheduler,device_addr,size,
                [&]{return !IsRegionGpuModified(device_addr,size) &&
                           !gpu_modified_ranges.Intersects(device_addr,size) &&
                           memory->IsValidGpuMapping(device_addr,0) &&
                           memory->ClampRangeSize(device_addr,size)==size;},
                [&](u8* dst,u32 start=0){memory->CopySparseMemory(device_addr+start,dst,size-start);});
            if(packed.first)return packed;
        }
    }
    if (!retain_index && !is_written && size <= STREAM_THRESHOLD && !IsRegionGpuModified(device_addr, size)) {
        if (stats) {
            auto& region = Stats().regions[RegionKey(device_addr)];
            ++region.stream_count;
            region.stream_bytes += size;
        }
        // bbport: the guest data is copied on a copy thread, started now; submission and
        // guest-visible fences wait for it (Scheduler::WaitHostCopies).
        if (!stream_buffer.mapped_data.empty() &&
            !BbToggle::Disabled(BbToggle::DeferredStreamCopies)) {
            if (const auto offset = stream_buffer.Reserve(size, instance.UniformMinAlignment())) {
                SmallGuestCopy({
                    .run = &RunGuestCopy,
                    .context = this,
                    .source = device_addr,
                    .destination = reinterpret_cast<u64>(stream_buffer.mapped_data.data() + *offset),
                    .size = size,
                    .extra = reinterpret_cast<u64>(static_cast<Buffer*>(&stream_buffer)),
                });
                return {&stream_buffer, *offset};
            }
        }
        const auto [data, offset] = stream_buffer.Map(size, instance.UniformMinAlignment());
        memory->CopySparseMemory(device_addr, data, size);
        stream_buffer.Commit();
        return {&stream_buffer, offset};
    }
    const u64 first_block = device_addr >> block_shift;
    const u64 last_block = (device_addr + size - 1) >> block_shift;
    // Some one-off bindings span the seam of adjacent dense arenas. An
    // entire migration can cost more than a frame. Stream only a bounded,
    // read-only CPU snapshot through the same ordered copy path as uniforms.
    static const bool stream_crossings=EmulatorSettingsImpl::Flag("BB_STREAM_CROSSING_READS",false);
    if (stream_crossings && !retain_index && !is_written && !is_texel_buffer && !sparse_buffers &&
        !bda_pagetable_buffer && size>STREAM_THRESHOLD && size<=512_KB) {
        const u64 first=first_block>>blocks_per_arena_page_shift;
        const u64 last=last_block>>blocks_per_arena_page_shift;
        if (first<last && last<num_arena_pages) {
            const auto* left=address_space.Get(first);
            const auto* right=address_space.Get(last);
            if (left!=right && ((left && left->SizeBytes()>=32_MB) ||
                               (right && right->SizeBytes()>=32_MB)) &&
                !stream_buffer.mapped_data.empty() &&
                !BbToggle::Disabled(BbToggle::DeferredStreamCopies) &&
                !IsRegionGpuModified(device_addr,size) &&
                !gpu_modified_ranges.Intersects(device_addr,size)) {
                static thread_local u64 window_ms=0, used=0, count=0, bytes=0;
                const u64 now=ArenaClockMs();
                if (now-window_ms>=16) { window_ms=now; used=0; }
                if (used+size<=1_MB) {
                    const u64 alignment=std::max<u64>(instance.UniformMinAlignment(),instance.StorageMinAlignment());
                    // Never wait for ring capacity or consume a watch still
                    // in use. Fall back to the regular cache on pressure.
                    if (const auto offset=stream_buffer.Reserve(size,alignment,false)) {
                        SmallGuestCopy({
                            .run=&RunGuestCopy, .context=this, .source=device_addr,
                            .destination=reinterpret_cast<u64>(stream_buffer.mapped_data.data()+*offset),
                            .size=size, .extra=reinterpret_cast<u64>(static_cast<Buffer*>(&stream_buffer)),
                        });
                        used+=size;
                        bytes+=size;
                        if (stats) {
                            auto& region=Stats().regions[RegionKey(device_addr)];
                            ++region.stream_count;
                            region.stream_bytes+=size;
                        }
                        if (++count<=4 || (count&1023)==0)
                            std::printf("Arena crossing: %llu streamed, %llu KiB total, %u bytes from %llu/%llu KiB; tick=%llu\n",
                                (unsigned long long)count,(unsigned long long)(bytes>>10),size,
                                (unsigned long long)(left ? left->SizeBytes()>>10 : 0),
                                (unsigned long long)(right ? right->SizeBytes()>>10 : 0),
                                (unsigned long long)BbProcessMemory::TickMilliseconds());
                        return {&stream_buffer,*offset};
                    }
                }
            }
        }
    }
    // Copy-shader HLE. Its bounding source slice may consist entirely of
    // per-frame guest data. Snapshot it in submit-owned stream storage if
    // it is CPU owned, freshly modified and naturally aligned. Never reuse
    // a previous snapshot. Do not clear dirty state in the dense mirror.
    if(XsSource::active && !is_written && !is_texel_buffer && !retain_index &&
       MeshUploads::input!='i' && MeshUploads::input!='v' &&
       size>STREAM_THRESHOLD && size<=512_KB && !(device_addr&3) &&
       !stats && !sparse_buffers && !bda_pagetable_buffer &&
       !stream_buffer.mapped_data.empty() && !BbToggle::Disabled(BbToggle::DeferredStreamCopies) &&
       memory_tracker->IsRegionCpuModified(device_addr,size) &&
       XsSource::budget.Admit(Crowd::serial.load(std::memory_order_acquire),device_addr,size) &&
       !IsRegionGpuModified(device_addr,size) && !gpu_modified_ranges.Intersects(device_addr,size) &&
       memory->IsValidGpuMapping(device_addr,0) && memory->ClampRangeSize(device_addr,size)==size){
        const auto align=std::max<u64>(instance.UniformMinAlignment(),instance.StorageMinAlignment());
        if(const auto slot=stream_buffer.Reserve(size,align,false)){
            SmallGuestCopy({
                .run=&RunGuestCopy,.context=this,.source=device_addr,
                .destination=reinterpret_cast<u64>(stream_buffer.mapped_data.data()+*slot),
                .size=size,.extra=reinterpret_cast<u64>(static_cast<Buffer*>(&stream_buffer))});
            XsSource::budget.Sent(size);
            return {&stream_buffer,*slot};
        }
    }
    if (CaptureBufferTiming()) arena_call={device_addr,size,is_written,is_texel_buffer,MeshUploads::input};
    const auto* arena = GetArena(first_block, last_block);
    if (Crowd::Test(Crowd::Backing) && !is_written && !is_texel_buffer &&
        !sparse_buffers && size && !stats && !bda_pagetable_buffer &&
        !BbToggle::Disabled(BbToggle::LockFreeUploadCheck)) {
        Crowd::Resident::Cover(arena,first_block,last_block,resident_ranges,
            [&]{EnsureResident(arena,first_block,last_block);});
        if (!memory_tracker->IsRegionCpuModified(device_addr,size)) {
            ++Crowd::stats.extra[11];
            return {arena,arena->Offset(device_addr)};
        }
    } else EnsureResident(arena, first_block, last_block);
    const u64 uploaded_before = BbStats::buffer_upload_bytes.load(std::memory_order_relaxed);
    SynchronizeMemory(arena, device_addr, size, is_written, is_texel_buffer);
    if (stats) {
        auto& region = Stats().regions[RegionKey(device_addr)];
        ++region.arena_count;
        region.arena_bytes += size;
        region.upload_bytes +=
            BbStats::buffer_upload_bytes.load(std::memory_order_relaxed) - uploaded_before;
    }
    if (is_written) {
        IndexVersions::Changed(device_addr,size);
        NoteMappedWrite(&scheduler,arena,arena->Offset(device_addr),size);
        gpu_modified_ranges.Add(device_addr, size);
        if(size==4 && MapDense(&scheduler) && arena->is_coherent && arena->mem_type==MemoryType::HostCached)
            Ready481::mail.hint(device_addr,size,(uintptr_t)static_cast<VkBuffer>(arena->Handle()),scheduler.CurrentTick());
        // Only the copy shader's destinations can be reproduced on the CPU. The write is
        // recorded after this call, possibly one submission later.
        if (Read425::Active() && !Read425::mirror)
            Read425::Hard(device_addr, size, scheduler.CurrentTick() + 1, is_texel_buffer);
    }
    return {arena, arena->Offset(device_addr)};
}

std::pair<const Buffer*, u64> BufferCache::ObtainBufferForImage(VAddr device_addr, u32 size) {
    if (IsRegionGpuModified(device_addr, size)) {
        XsSource::Scope normal(false);
        return ObtainBuffer(device_addr, size, false);
    }
    const auto staging = staging_pool.Request(size, VideoCore::MemoryType::HostUncached,
                                              instance.StorageMinAlignment());
    if (!BbToggle::Disabled(BbToggle::DeferredUploads)) {
        // bbport: texture data is copied on the copy threads (streaming: 100+ MB per frame);
        // the upload reads the staging only after submission, which waits for the copies.
        constexpr u64 Chunk = 1_MB;
        for (u64 offset = 0; offset < staging.size; offset += Chunk) {
            const BbCopy::Item item{
                .run = &RunGuestCopy,
                .context = this,
                .source = device_addr + offset,
                .destination = reinterpret_cast<u64>(staging.mapped + offset),
                .size = std::min(Chunk, staging.size - offset),
                .extra = reinterpret_cast<u64>(staging.buffer),
            };
            if (staging.size < Chunk) {
                SmallGuestCopy(item);
            } else {
                BbCopy::Async([item] { item.run(item); });
            }
        }
        return {staging.buffer, staging.offset};
    }
    memory->CopySparseMemory(device_addr, staging.mapped, staging.size);
    staging.Flush();
    return {staging.buffer, staging.offset};
}

bool BufferCache::IsRegionCpuModified(VAddr addr, size_t size) {
    return memory_tracker->IsRegionCpuModified(addr, size);
}

bool BufferCache::IsRegionGpuModified(VAddr addr, size_t size) {
    return memory_tracker->IsRegionGpuModified(addr, size);
}

void BufferCache::ProcessFaultBuffer() {
    fault_manager->ProcessFaultBuffer();
}

void BufferCache::SynchronizeDmaBuffers() {
    for (const auto& range : resident_ranges) {
        const u64 page = range.start >> (arena_page_bits - block_shift);
        const VAddr device_addr = range.start << block_shift;
        const u64 size = (range.end - range.start) << block_shift;
        SynchronizeMemory(address_space.Get(page), device_addr, size, false, false);
    }
}

const Buffer* BufferCache::GetArena(u64 first_block, u64 last_block) {
    if (!sparse_buffers) {
        const auto* arena = GetDenseArena(first_block, last_block);
        arena->arena_last_use_ms = AuditCoarseMs(); // audit 2026-12-05: was a clock read per bind
        return arena;
    }
    const u64 first_page = first_block >> blocks_per_arena_page_shift;
    const u64 last_page = last_block >> blocks_per_arena_page_shift;
    ASSERT_MSG(last_page - first_page <= 1,
               "Buffer request cannot span more than two VA arena pages");

    const auto* first_arena = address_space.Get(first_page);
    const auto* last_arena = address_space.Get(last_page);
    if (first_arena == last_arena) {
        if (!first_arena) {
            const u64 base_block = Common::AlignDownPow2<u64>(first_block, blocks_per_arena_page);
            const u64 num_pages = last_page - first_page + 1;
            const auto* new_arena =
                &arenas.emplace_back(instance, base_block << block_shift,
                                     num_pages << arena_page_bits, MemoryType::Sparse);
            address_space.Set(first_page, new_arena);
            address_space.Set(last_page, new_arena);
        }
        return address_space.Get(first_page);
    }

    LOG_WARNING(Render, "Migrating arena");

    const u64 first_addr = first_arena ? first_arena->cpu_addr : (first_page << arena_page_bits);
    const u64 first_size = first_arena ? first_arena->size_bytes : arena_page_size;
    const u64 last_size = last_arena ? last_arena->size_bytes : arena_page_size;

    const u64 base_block = first_addr >> block_shift;
    const u64 total_size = first_size + last_size;
    const u64 end_block = (first_addr + total_size) >> block_shift;
    auto* new_arena = &arenas.emplace_back(instance, first_addr, total_size, MemoryType::Sparse);
    auto* bind = BindsForArena(new_arena);
    resident_ranges.ForEachInRange(base_block, end_block, [&](const Backing& backing) {
        const u64 start = std::max(base_block, backing.start);
        const u64 end = std::min(end_block, backing.end);
        bind->binds.push_back(vk::SparseMemoryBind{
            .resourceOffset = (start - base_block) << block_shift,
            .size = (end - start) << block_shift,
            .memory = backing.memory,
            .memoryOffset = backing.offset + ((start - backing.start) << block_shift),
        });
    });

    u64 base_page = first_addr >> arena_page_bits;
    for (u32 page = 0; page < (first_size >> arena_page_bits); ++page) {
        address_space.Set(base_page + page, new_arena);
    }
    base_page = last_page;
    for (u32 page = 0; page < (last_size >> arena_page_bits); ++page) {
        address_space.Set(base_page + page, new_arena);
    }
    return new_arena;
}

void BufferCache::UpdateDensePageTable(const Buffer* arena, std::span<const Interval> ranges) {
    u64 count = 0;
    for (const auto& range : ranges) {
        count += range.end - range.start;
    }
    if (!count) {
        return;
    }
    VmaAllocationInfo allocation{};
    vmaGetAllocationInfo(instance.GetAllocator(), arena->buffer.allocation, &allocation);
    for (const auto& range : ranges) {
        Backing backing;
        backing.start = range.start;
        backing.end = range.end;
        backing.memory = allocation.deviceMemory;
        backing.offset = allocation.offset + (range.start << block_shift) - arena->cpu_addr;
        resident_ranges.Add(backing);
    }
    if (!bda_pagetable_buffer) return;
    const auto staging = staging_pool.Request(count * sizeof(vk::DeviceAddress), MemoryType::HostUncached);
    auto* addresses = reinterpret_cast<vk::DeviceAddress*>(staging.mapped);
    boost::container::small_vector<vk::BufferCopy, 8> copies;
    u64 offset = staging.offset;
    for (const auto& range : ranges) {
        for (u64 block = range.start; block < range.end; ++block) {
            *addresses++ = arena->BufferDeviceAddress() + (block << block_shift) - arena->cpu_addr;
        }
        const u64 bytes = (range.end - range.start) * sizeof(vk::DeviceAddress);
        copies.emplace_back(offset, range.start * sizeof(vk::DeviceAddress), bytes);
        offset += bytes;
    }
    staging.Flush();
    runtime.CopyBuffer(staging.buffer, bda_pagetable_buffer.get(), copies);
}

const Buffer* BufferCache::GetDenseArena(u64 first_block, u64 last_block) {
    u64 first_page = first_block >> blocks_per_arena_page_shift;
    u64 last_page = last_block >> blocks_per_arena_page_shift;
    ASSERT(last_page < num_arena_pages);
    if (const auto* existing = address_space.Get(first_page);
        existing && existing->IsInBounds(first_block << block_shift,
                                         (last_block - first_block + 1) << block_shift)) {
        if (existing->arena_growth_padding_bytes) {
            auto* arena = const_cast<Buffer*>(existing);
            arena->arena_required_begin = std::min(arena->arena_required_begin,
                                                   first_page << arena_page_bits);
            arena->arena_required_end = std::max(arena->arena_required_end,
                                                (last_page + 1) << arena_page_bits);
            const u64 padding = arena->SizeBytes() -
                                (arena->arena_required_end - arena->arena_required_begin);
            ASSERT(padding <= arena->arena_growth_padding_bytes);
            dense_growth_padding_used_bytes -= arena->arena_growth_padding_bytes - padding;
            arena->arena_growth_padding_bytes = padding;
        }
        return existing;
    }
    BbFrameProfile::Scope growth_profile{BbFrameProfile::arena_growth_ns};
    // A loading burst can allocate a larger replacement before the normal
    // submission cleanup has retired old buffers. Complete that work first
    // when the app is near its combined CPU/GPU limit. Re-scan the address
    // table below because the cleanup may have removed cold CPU-backed arenas.
    static const u64 drain_threshold = EmulatorSettingsImpl::Number("BB_BUFFER_DRAIN_MB", 0) * 1024ull * 1024;
    if (drain_threshold && BbProcessMemory::Get().private_bytes >= drain_threshold) {
        const u64 bytes = CollectColdDenseArenas(ArenaClockMs(), 2000, 256_MB);
        scheduler.Finish();
        scheduler.PopPendingOperations();
        staging_pool.ReclaimCompletedUploads();
        std::printf("Allocation pressure: completed pending GPU work before growing a buffer arena; %llu KiB cold buffers retired\n", bytes >> 10);
    }
    std::vector<const Buffer*> previous;
    bool expanded;
    do {
        expanded = false;
        for (u64 page = first_page; page <= last_page; ++page) {
            const auto* old = address_space.Get(page);
            if (!old) {
                continue;
            }
            if (std::find(previous.begin(), previous.end(), old) == previous.end()) {
                previous.push_back(old);
            }
            const u64 begin = old->cpu_addr >> arena_page_bits;
            const u64 end = (old->cpu_addr + old->size_bytes - 1) >> arena_page_bits;
            if (begin < first_page || end > last_page) {
                first_page = std::min(first_page, begin);
                last_page = std::max(last_page, end);
                expanded = true;
            }
        }
    } while (expanded);
    // Drop the old arenas' unused outer padding rather than copying its
    // speculative charge into every replacement. Requested/resident data is
    // still fully enclosed, and old handles keep their charge until the fence.
    first_page = first_block >> blocks_per_arena_page_shift;
    last_page = last_block >> blocks_per_arena_page_shift;
    for (const auto* old : previous) {
        first_page = std::min(first_page, old->arena_required_begin >> arena_page_bits);
        last_page = std::max(last_page, (old->arena_required_end - 1) >> arena_page_bits);
    }
    const VAddr required_begin = first_page << arena_page_bits;
    const VAddr required_end = (last_page + 1) << arena_page_bits;
    u64 added_padding = 0;
    // A newly seen index list is often immediately followed by the mesh.
    // Reserve just the adjacent empty pages in this allocation. Reuse the
    // existing cap and accounting; never join other arenas speculatively.
    static const bool adjacent=EmulatorSettingsImpl::Flag("BB_INDEX_ADJACENT",false);
    if (adjacent && MeshUploads::input=='I' && previous.empty() &&
        MeshUploads::Adjacent::current && !bda_pagetable_buffer &&
        dense_growth_padding_budget_bytes > dense_growth_padding_used_bytes) {
        const u64 reserve=std::min<u64>(16_MB,dense_growth_padding_budget_bytes/3);
        const u64 balance=dense_growth_padding_budget_bytes-dense_growth_padding_used_bytes;
        if (balance>reserve && BbProcessMemory::Get().available_commit>160_MB) {
            const u64 end=MeshUploads::Adjacent::End();
            const u64 cap=std::min<u64>(balance-reserve,2_MB);
            if (end>required_end && end-required_end<=cap) {
                const u64 pages=(end-required_end+arena_page_size-1)>>arena_page_bits;
                const u64 padding=pages<<arena_page_bits;
                if (padding<=cap && last_page+pages<num_arena_pages &&
                    required_end-required_begin+padding<=instance.GetMaxBufferSize()) {
                    u64 i=1;
                    for (;i<=pages && !address_space.Get(last_page+i);++i) {}
                    if (i>pages) {
                        last_page+=pages;
                        added_padding=padding;
                        dense_growth_padding_used_bytes+=padding;
                    }
                }
            }
        }
    }
    const u64 required = required_end - required_begin;
    // Prevent repeated whole-buffer migrations at both ends of a large
    // merged range. Count old and new padding until the old fence completes.
    const bool watch_growth = Crowd::Mode()=='O' && required>=64_MB && !previous.empty();
    u64 former_low=required_begin, former_high=required_end, largest=0;
    if (watch_growth) {
        for(const auto* old: previous) {
            former_low=std::min<u64>(former_low,old->cpu_addr);
            former_high=std::max<u64>(former_high,old->cpu_addr + old->SizeBytes());
            largest=std::max<u64>(largest,old->SizeBytes());
        }
    }
    bool fixed=false;
    if(watch_growth && !bda_pagetable_buffer && arena_page_size==64_KB && required>=96_MB &&
       EmulatorSettingsImpl::Flag("BB_DENSE_MERGE_TAIL",true) &&
       dense_growth_padding_budget_bytes>dense_growth_padding_used_bytes && required<instance.GetMaxBufferSize()) {
        const u64 room=std::min<u64>({24_MB, dense_growth_padding_budget_bytes-dense_growth_padding_used_bytes,
                                      instance.GetMaxBufferSize()-required});
        const auto mem=BbProcessMemory::Get();
        if(room>=1_MB && mem.app_info_valid && mem.available_commit>required+room+384_MB){
            XsGuard::Edges edges{first_page,last_page+1};
            edges.Cover(num_arena_pages,room>>arena_page_bits,4_MB>>arena_page_bits,
                        former_low>>arena_page_bits,former_high>>arena_page_bits,[&](u64 p){
                const auto* next=address_space.Get(p);
                return !next || std::find(previous.begin(),previous.end(),next)!=previous.end();
            });
            first_page=edges.low;
            last_page=edges.high-1;
            added_padding=((edges.high-edges.low)<<arena_page_bits)-required;
            dense_growth_padding_used_bytes+=added_padding;
            fixed=true;
        }
    }
    if(!fixed){
    const u64 merge_bytes = [&](u64 last_page, u64 required_begin, u64 required_end) __attribute__((noinline)) noexcept -> u64 {
        u64 added_padding = 0;
        // Large mesh merges are often followed by an overlapping read just past
        // the end. Reserve at most 1 MiB here instead of replacing the whole
        // allocation again for a few pages. Keep the required range unchanged.
        if (previous.size() > 1 && !bda_pagetable_buffer &&
            required_end - required_begin >= 64_MB && arena_page_size <= 1_MB &&
            dense_growth_padding_used_bytes < dense_growth_padding_budget_bytes) {
            static const bool merge_tail = EmulatorSettingsImpl::Flag("BB_DENSE_MERGE_TAIL", true);
            const u64 reserve = std::min<u64>(16_MB, dense_growth_padding_budget_bytes / 3);
            const u64 balance = dense_growth_padding_budget_bytes - dense_growth_padding_used_bytes;
            const u64 required_size = required_end - required_begin;
            const u64 device_limit = instance.GetMaxBufferSize();
            if (merge_tail && balance > reserve && required_size < device_limit &&
                BbProcessMemory::Get().available_commit > required_size + 1_MB + 128_MB) {
                const u64 allowance = std::min<u64>({1_MB, balance - reserve, device_limit - required_size});
                for (u64 pages = allowance >> arena_page_bits; pages && last_page + 1 < num_arena_pages; --pages) {
                    // A retiring arena can still own its unused outer padding.
                    // Never cross a live neighbour or release a pending charge.
                    const auto* next = address_space.Get(last_page + 1);
                    if (next && std::find(previous.begin(), previous.end(), next) == previous.end()) break;
                    ++last_page;
                    added_padding += arena_page_size;
                }
                dense_growth_padding_used_bytes += added_padding;
            }
        }
        return added_padding;
    }(last_page, required_begin, required_end);
    last_page += merge_bytes >> arena_page_bits;
    added_padding += merge_bytes;
    // A camera sweep can reveal adjacent bindings a page at a time. Replacing
    // and copying a 16 MiB arena for each 64 KiB tail serializes the GPU at the
    // retirement limit. Reserve a small empty tail/head on growth, without
    // merging a neighbouring arena or making the extra pages resident in BDA.
    // Single-arena growth skips large jumps,
    // or near the app limit. Old padding remains charged until GPU completion.
    if (previous.size() == 1 && dense_growth_padding_budget_bytes) {
        const auto* old = previous.front();
        const u64 old_first = old->arena_required_begin >> arena_page_bits;
        const u64 old_last = (old->arena_required_end - 1) >> arena_page_bits;
        const u64 required_size = (last_page - first_page + 1) << arena_page_bits;
        const u64 old_required_size = old->arena_required_end - old->arena_required_begin;
        const bool tail = first_page == old_first && last_page > old_last;
        const bool head = last_page == old_last && first_page < old_first;
        // audit round 3d: a third of the budget (up to 16 MiB) is kept for big arenas, whose replacement is a
        // big new buffer plus a copy; small ones share the rest as before.
        const bool big = old_required_size >= 32_MB;
        const u64 big_reserve = std::min<u64>(16_MB, dense_growth_padding_budget_bytes / 3);
        const u64 usable = big ? dense_growth_padding_budget_bytes : dense_growth_padding_budget_bytes - big_reserve;
        const u64 growth = required_size > old_required_size ? required_size - old_required_size : 0;
        const u64 wanted = big ? std::min<u64>(std::max<u64>(old_required_size / 8, growth * 2), 16_MB)
                               : std::min<u64>(std::max<u64>(old_required_size / 4, 1_MB), 8_MB); // audit: was old/8, 1 MiB
        if (dense_growth_padding_used_bytes < usable &&
            required_size <= instance.GetMaxBufferSize() &&
            old_required_size >= 1_MB && growth <= (big ? 32_MB : 8_MB) && // audit 2026-12-05: was 1 MiB
            (tail || head) &&
            BbProcessMemory::Get().available_commit > (big ? wanted : required_size) + 128_MB) {
            const u64 allowance = std::min({wanted,
                usable - dense_growth_padding_used_bytes,
                instance.GetMaxBufferSize() - required_size});
            for (u64 pages = allowance >> arena_page_bits; pages; --pages) {
                if (tail) {
                    if (last_page + 1 >= num_arena_pages) break;
                    const auto* neighbour = address_space.Get(last_page + 1);
                    if (neighbour && neighbour != old) break;
                    ++last_page;
                } else {
                    if (first_page == 0) break;
                    const auto* neighbour = address_space.Get(first_page - 1);
                    if (neighbour && neighbour != old) break;
                    --first_page;
                }
                added_padding += arena_page_size;
            }
            dense_growth_padding_used_bytes += added_padding;
        }
    }
    }
    const VAddr base = first_page << arena_page_bits;
    const u64 size = (last_page - first_page + 1) << arena_page_bits;
    if (watch_growth && CaptureBufferTiming() && Crowd::Tracking()) {
        const auto& q=arena_call;
        const bool overlap=q.bytes && (IsRegionGpuModified(q.addr,q.bytes)||gpu_modified_ranges.Intersects(q.addr,q.bytes));
        std::printf("XsGrow tick=%llu path=%c wr=%d texel=%d gpu=%u bda=%u at=%llx bytes=%llu old=%zu largest=%llu lo=%llx end=%llx need=%llu left=%llu right=%llu fixed=%u\n",
                    (unsigned long long)BbProcessMemory::TickMilliseconds(),q.kind?q.kind:'-',int(q.write),int(q.texel),
                    unsigned(overlap),unsigned(bool(bda_pagetable_buffer)),(unsigned long long)q.addr,(unsigned long long)q.bytes,
                    previous.size(),(unsigned long long)(largest>>10),(unsigned long long)required_begin,
                    (unsigned long long)required_end,(unsigned long long)(required>>10),(unsigned long long)((required_begin-base)>>10),
                    (unsigned long long)((base+size-required_end)>>10),unsigned(fixed));
    }
    if (CaptureBufferTiming()) {
        static thread_local u32 growth_lines=0;
        if (++growth_lines<6000 || size>=32_MB) {
            const auto& c=arena_call;
            std::printf("Dense req: %c %u %u gpu=%u bda=%u at=%llx bytes=%llu base=%llx len=%llu old=%zu pad=%llu tick=%llu\n",
                 c.kind,unsigned(c.write),unsigned(c.texel),
                 unsigned(c.bytes && (IsRegionGpuModified(c.addr,c.bytes)||gpu_modified_ranges.Intersects(c.addr,c.bytes))),
                 unsigned(bool(bda_pagetable_buffer)),(unsigned long long)c.addr,(unsigned long long)c.bytes,
                 (unsigned long long)base,(unsigned long long)size,previous.size(),
                 (unsigned long long)added_padding,(unsigned long long)BbProcessMemory::TickMilliseconds());
        }
    }
    if (BbFaultProfile::Enabled()) {
        ++BbFrameProfile::arena_creates;
        BbFrameProfile::arena_new_bytes += size;
        if (!previous.empty()) ++BbFrameProfile::arena_migrations;
        for (const auto* old : previous) BbFrameProfile::arena_old_bytes += old->SizeBytes();
    }
    ASSERT_MSG(size <= instance.GetMaxBufferSize(), "Conventional buffer arena exceeds the device buffer limit");
    const auto audit_grow_t0 = std::chrono::steady_clock::now();
    auto* arena = &arenas.emplace_back(instance, base, size,
        MapDense(&scheduler) && base ? MemoryType::HostCached : MemoryType::DeviceLocal);
    NoteMappedWrite(&scheduler,arena,0,size);
    if (!previous.empty()) ++MeshUploads::generation;
    if ((size>=32_MB || !previous.empty()) && CaptureBufferTiming()) {
        std::printf("Hitch allocation: size_kib=%llu replaces=%zu begin_us=%llu end_us=%llu submit_tick=%llu\n",
            (unsigned long long)(size>>10),previous.size(),
            (unsigned long long)std::chrono::duration_cast<std::chrono::microseconds>(audit_grow_t0.time_since_epoch()).count(),
            (unsigned long long)ArenaClockUs(),(unsigned long long)scheduler.CurrentTick());
    }
    if (size >= 32_MB) { // audit round 3d: big replacements and how long the new buffer took
        static u32 audit_grow_lines = 0;
        u64 old_bytes = 0;
        for (const auto* old : previous) old_bytes += old->SizeBytes();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - audit_grow_t0).count();
        if (audit_grow_lines < 400 || ms >= 50.0) {
            ++audit_grow_lines;
            std::printf("Arena growth: %llu KiB arena (padding %llu KiB) replaces %zu of %llu KiB; new buffer %.1f ms; padding charge %llu of %llu KiB; request %llu KiB; tick=%llu\n",
                (unsigned long long)(size >> 10), (unsigned long long)(added_padding >> 10), previous.size(),
                (unsigned long long)(old_bytes >> 10), ms, (unsigned long long)(dense_growth_padding_used_bytes >> 10),
                (unsigned long long)(dense_growth_padding_budget_bytes >> 10),
                (unsigned long long)(((last_block-first_block+1)<<block_shift)>>10),
                (unsigned long long)BbProcessMemory::TickMilliseconds());
        }
    }
    arena->arena_required_begin = required_begin;
    arena->arena_required_end = required_end;
    arena->arena_growth_padding_bytes = added_padding;
    boost::container::small_vector<Interval, 16> preserved;
    for (const auto* old : previous) {
        boost::container::small_vector<vk::BufferCopy, 8> copies;
        resident_ranges.ForEachInRange(old->cpu_addr >> block_shift,
                                      (old->cpu_addr + old->size_bytes) >> block_shift,
                                      [&](const Backing& range) {
            preserved.push_back({range.start, range.end});
            const u64 address = range.start << block_shift;
            copies.emplace_back(address - old->cpu_addr, address - base,
                                (range.end - range.start) << block_shift);
            if (BbFaultProfile::Enabled())
                BbFrameProfile::arena_copy_bytes += (range.end - range.start) << block_shift;
        });
        if (!copies.empty()) {
            runtime.CopyBuffer(old, arena, copies);
            // The new arena holds the old content only once the GPU has run this copy.
            if (Read425::Active()) Read425::moves.Add(base, size, scheduler.CurrentTick() + 1);
        }
    }
    for (const auto* old : previous) {
        const u64 old_first = old->cpu_addr >> arena_page_bits;
        const u64 old_end = (old->cpu_addr + old->SizeBytes()) >> arena_page_bits;
        for (u64 page = old_first; page < old_end; ++page)
            if (page < first_page || page > last_page) address_space.Set(page, nullptr);
    }
    for (u64 page = first_page; page <= last_page; ++page) {
        address_space.Set(page, arena);
    }
    UpdateDensePageTable(arena, preserved);
    if (!previous.empty()) retirement_grace={};
    for (const auto* old : previous) {
        BindingMoves::Moved(old,arena);
        const u64 retired=old->SizeBytes();
        pending_dense_copy_bytes+=retired;
        BbMemoryLedger::Defer(instance.GetAllocator(),old->buffer.allocation,scheduler.CurrentTick());
        scheduler.DeferOperation([this,old,retired] {
            const u64 destroy_start=(retired>=16_MB && CaptureBufferTiming()) ? ArenaClockUs() : 0;
            const_cast<Buffer*>(old)->buffer.Destroy();
            if (destroy_start) {
                const u64 end=ArenaClockUs();
                std::printf("Hitch destroy: size_kib=%llu begin_us=%llu end_us=%llu duration_us=%llu\n",
                    (unsigned long long)(retired>>10),(unsigned long long)destroy_start,
                    (unsigned long long)end,(unsigned long long)(end-destroy_start));
            }
            pending_dense_copy_bytes-=retired;
            ASSERT(dense_growth_padding_used_bytes >= old->arena_growth_padding_bytes);
            dense_growth_padding_used_bytes -=
                std::exchange(const_cast<Buffer*>(old)->arena_growth_padding_bytes, 0);
        });
    }
    return arena;
}

void BufferCache::EnsureResident(const Buffer* arena, u64 first_block, u64 last_block) {
    u32 resident_blocks{};
    IntervalList bind_ranges;
    resident_ranges.ForEachGap(first_block, last_block + 1, [&](u64 start, u64 end) {
        resident_blocks += end - start;
        bind_ranges.Add({start, end});
    });

    if (bind_ranges.Empty()) {
        return;
    }
    if (!sparse_buffers) {
        boost::container::small_vector<Interval, 8> ranges;
        for (const auto& range : bind_ranges) {
            ranges.push_back(range);
        }
        UpdateDensePageTable(arena, ranges);
        return;
    }
    BbStats::Timer timer{BbStats::t_resident};

    const vk::MemoryAllocateInfo alloc_info = {
        .allocationSize = resident_blocks << block_shift,
        .memoryTypeIndex = arena_memory_type_index,
    };
    const auto device_memory = Vulkan::Check(instance.GetDevice().allocateMemory(alloc_info));

    boost::container::small_vector<vk::BufferCopy, 8> copies;
    const auto staging =
        staging_pool.Request(resident_blocks * sizeof(vk::DeviceAddress), MemoryType::HostUncached);

    u64 memory_offset{};
    ArenaBinds* binds = BindsForArena(arena);
    auto* bda_addrs = reinterpret_cast<vk::DeviceAddress*>(staging.mapped);
    u64 offset = staging.offset;
    for (const auto& range : bind_ranges) {
        Backing backing;
        backing.start = range.start;
        backing.end = range.end;
        backing.memory = device_memory;
        backing.offset = memory_offset;
        resident_ranges.Add(backing);

        LOG_INFO(Render, "Making range start={}, end={} resident", backing.start, backing.end);

        const auto& bind = binds->binds.emplace_back(vk::SparseMemoryBind{
            .resourceOffset = (range.start << block_shift) - arena->cpu_addr,
            .size = (range.end - range.start) << block_shift,
            .memory = device_memory,
            .memoryOffset = memory_offset,
        });
        memory_offset += bind.size;

        for (u32 block = 0; block < bind.size; block += block_size) {
            *(bda_addrs++) = arena->BufferDeviceAddress() + bind.resourceOffset + block;
        }
        const u64 copy_size = (backing.end - backing.start) * sizeof(vk::DeviceAddress);
        copies.emplace_back(offset, backing.start * sizeof(vk::DeviceAddress), copy_size);
        offset += copy_size;
    }

    staging.Flush();
    runtime.CopyBuffer(staging.buffer, bda_pagetable_buffer.get(), copies);
}

[[gnu::noinline]] static void NoteUploads425(const Vulkan::Scheduler& scheduler, VAddr base,
                                             const vk::BufferCopy* copies, size_t count) noexcept {
    if (!Read425::Active()) return;
    const auto tick = scheduler.CurrentTick();
    const auto order = Read425::UploadOrder();
    for (size_t i = 0; i < count; ++i)
        Read425::uploads.Stamp(base + copies[i].dstOffset, copies[i].size, tick, order);
}
[[gnu::noinline]] static void NoteHardWrite425(const Vulkan::Scheduler& scheduler, VAddr address,
                                               u64 size) noexcept {
    if (Read425::Active())
        Read425::hard.Stamp(address, size, scheduler.CurrentTick() + 1, Read425::Census::Key('I', 0, size));
}

bool BufferCache::SynchronizeMemory(const Buffer* arena, VAddr device_addr, u32 size,
                                    bool is_written, bool is_texel_buffer) {
    boost::container::small_vector<vk::BufferCopy, 4> copies;
    size_t total_size_bytes{};
    const Buffer* src_buffer{};
    memory_tracker->ForEachUploadRange(
        device_addr, size, is_written,
        [&](u64 addr, u64 size) {
            IndexVersions::Changed(addr,size);
            copies.emplace_back(total_size_bytes, addr, size);
            total_size_bytes += size;
        },
        [&] { src_buffer = UploadCopies(arena, copies, total_size_bytes); });

    if (src_buffer) {
        runtime.CopyBuffer(src_buffer, arena, copies);
        NoteUploads425(scheduler, arena->cpu_addr, copies.data(), copies.size());
        ++MeshUploads::generation;
    }
    if (is_texel_buffer && !is_written) {
        const bool copied=SynchronizeMemoryFromImage(arena, device_addr, size);
        if (copied) IndexVersions::Changed(device_addr,size);
        if (copied) ++MeshUploads::generation;
        return copied;
    }
    return false;
}

const Buffer* BufferCache::UploadCopies(const Buffer* arena, std::span<vk::BufferCopy> copies,
                                        size_t total_size_bytes) {
    if (copies.empty()) {
        return nullptr;
    }
    BbStats::buffer_upload_bytes.fetch_add(total_size_bytes, std::memory_order_relaxed);
    const auto staging = staging_pool.Request(total_size_bytes, MemoryType::HostUncached);
    // bbport: the guest memory is copied into staging on the copy threads, started now in
    // groups of about 1 MiB; submission and guest-visible fences wait for them
    // (Scheduler::WaitHostCopies).
    const bool deferred=MeshUploads::input!='I' && !BbToggle::Disabled(BbToggle::DeferredUploads);
    if (deferred && total_size_bytes < 1_MB) {
        // Small uploads join the calling thread's batch.
        for (auto& copy : copies) {
            SmallGuestCopy({
                .run = &RunGuestCopy,
                .context = this,
                .source = copy.dstOffset,
                .destination = reinterpret_cast<u64>(staging.mapped + copy.srcOffset),
                .size = copy.size,
                .extra = reinterpret_cast<u64>(staging.buffer),
            });
            copy.srcOffset += staging.offset;
            copy.dstOffset -= arena->cpu_addr;
        }
        return staging.buffer;
    }
    if (deferred) {
        struct HostCopy {
            VAddr source;
            u8* destination;
            u64 size;
        };
        using Group = boost::container::small_vector<HostCopy, 8>;
        auto group = std::make_shared<Group>();
        u64 group_bytes = 0;
        const auto launch = [&] {
            BbCopy::Async([group, memory = memory, staging] {
                for (const auto& copy : *group) {
                    memory->CopySparseMemory(copy.source, copy.destination, copy.size);
                }
                staging.Flush();
            });
        };
        for (auto& copy : copies) {
            group->push_back({copy.dstOffset, staging.mapped + copy.srcOffset, copy.size});
            group_bytes += copy.size;
            copy.srcOffset += staging.offset;
            copy.dstOffset -= arena->cpu_addr;
            if (group_bytes >= 1_MB) {
                launch();
                group = std::make_shared<Group>();
                group_bytes = 0;
            }
        }
        if (!group->empty()) {
            launch();
        }
        return staging.buffer;
    }
    const auto copy = [&](std::size_t i) {
        memory->CopySparseMemory(copies[i].dstOffset, staging.mapped + copies[i].srcOffset,
                                 copies[i].size);
    };
    if (total_size_bytes >= 2_MB && copies.size() > 1) {
        BbCopy::ParallelFor(copies.size(), copy);
    } else {
        for (std::size_t i = 0; i < copies.size(); ++i) {
            copy(i);
        }
    }
    for (auto& copy : copies) {
        copy.srcOffset += staging.offset;
        copy.dstOffset -= arena->cpu_addr;
    }
    staging.Flush();
    return staging.buffer;
}

bool BufferCache::SynchronizeMemoryFromImage(const Buffer* arena, VAddr device_addr, u32 size) {
    if (auto type = texture_cache.IsMeta(device_addr)) {
        if (*type == TextureCache::MetaType::HTile) {
            static constexpr u32 ZmaskUncompressed = 0xf;
            runtime.FillBuffer(arena, arena->Offset(device_addr), size, ZmaskUncompressed);
            NoteHardWrite425(scheduler, device_addr, size);
            return true;
        } else {
            LOG_WARNING(Render_Vulkan, "Unhandled metadata type {}", magic_enum::enum_name(*type));
        }
    }
    // bbport: most texel buffers alias no image; remember misses until images change.
    const u64 generation = texture_cache.RegistryGeneration();
    auto& miss = image_miss_cache[((device_addr >> 6) ^ size * 0x9E3779B1u) % image_miss_cache.size()];
    if (miss.address == device_addr && miss.size == size && miss.generation == generation &&
        !BbToggle::Disabled(BbToggle::TextureBindingMemo)) {
        return false;
    }
    const ImageId image_id = texture_cache.FindImageFromRange(device_addr, size);
    if (!image_id) {
        miss = {device_addr, size, generation};
        return false;
    }
    // bbport: the lookups above only read what the texture binding helper leaves alone; the
    // copy below changes image state, so the helper finishes first.
    runtime.BeforeImageAccess();
    Image& image = texture_cache.GetImage(image_id);
    ASSERT_MSG(device_addr == image.info.guest_address,
               "Texel buffer aliases image subresources {:x} : {:x}", device_addr,
               image.info.guest_address);
    const u64 arena_offset = arena->Offset(device_addr);
    // The image's mips are copied into the arena below (hard write).
    NoteHardWrite425(scheduler, device_addr, image.info.guest_size);
    boost::container::small_vector<vk::BufferImageCopy, 8> buffer_copies;
    for (u32 mip = 0; mip < image.info.resources.levels; mip++) {
        const auto& mip_info = image.info.mips_layout[mip];
        const u32 width = std::max(image.info.size.width >> mip, 1u);
        const u32 height = std::max(image.info.size.height >> mip, 1u);
        const u32 depth = std::max(image.info.size.depth >> mip, 1u);
        if (arena_offset + mip_info.offset + mip_info.size > arena->size_bytes) {
            break;
        }
        buffer_copies.push_back(vk::BufferImageCopy{
            .bufferOffset = mip_info.offset,
            .bufferRowLength = mip_info.pitch,
            .bufferImageHeight = mip_info.height,
            .imageSubresource{
                .aspectMask = image.aspect_mask & ~vk::ImageAspectFlagBits::eStencil,
                .mipLevel = mip,
                .baseArrayLayer = 0,
                .layerCount = image.info.resources.layers,
            },
            .imageOffset = {0, 0, 0},
            .imageExtent = {width, height, depth},
        });
    }
    if (buffer_copies.empty()) {
        return false;
    }
    auto& tile_manager = texture_cache.GetTileManager();
    tile_manager.TileImage(image, buffer_copies, arena, arena_offset);
    return true;
}

void BufferCache::SubmitPendingArenaBinds(Vulkan::SubmitInfo& info) {
    if (pending_binds.empty()) {
        return;
    }

    std::vector<vk::SparseBufferMemoryBindInfo> buffer_binds;
    buffer_binds.reserve(pending_binds.size());

    for (const auto& binds : pending_binds) {
        buffer_binds.emplace_back(vk::SparseBufferMemoryBindInfo{
            .buffer = binds.arena->Handle(),
            .bindCount = static_cast<u32>(binds.binds.size()),
            .pBinds = binds.binds.data(),
        });
    }

    const u64 signal_tick = memory_semaphore.NextTick();
    const auto signal_sema = memory_semaphore.Handle();

    const vk::TimelineSemaphoreSubmitInfo timeline_si = {
        .signalSemaphoreValueCount = 1u,
        .pSignalSemaphoreValues = &signal_tick,
    };

    const vk::BindSparseInfo sparse_info = {
        .pNext = &timeline_si,
        .bufferBindCount = static_cast<u32>(buffer_binds.size()),
        .pBufferBinds = buffer_binds.data(),
        .signalSemaphoreCount = 1u,
        .pSignalSemaphores = &signal_sema,
    };

    info.AddWait(signal_sema, signal_tick);
    auto submit_result = instance.GetGraphicsQueue().bindSparse(sparse_info);
    ASSERT_MSG(submit_result != vk::Result::eErrorDeviceLost, "Device lost during submit");

    pending_binds.clear();
}

} // namespace VideoCore
