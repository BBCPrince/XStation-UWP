// SPDX-License-Identifier: GPL-2.0-or-later
// Physical, unused BC images only. No command recording, game memory, views,
// or cleared-image state on the release worker. Destruction stays outside the lock.
extern std::atomic<bool> bb_gc_objects_high;
namespace {
struct Counts476 {
    std::atomic<u64> ready{},recycled{},blank{},cold{},other{},coldUs{},otherUs{},built{},lost{};
};
Counts476 stats476;
bool Take476(Vulkan::Runtime& rt,UniqueImage& dst,const vk::ImageCreateInfo& ci) {
    if(xs_speculative || !Shape472(ci) || ci.pQueueFamilyIndices)return false;
    auto& s=Stock();
    std::unique_ptr<UniqueImage> item;
    {
        std::scoped_lock guard{s.lock};
        if(s.owner!=&rt || (!s.rawCount && !Learn482::enabled()))return false;
        for(auto& shape:s.shapes) {
            if(shape.key!=ci)continue;
            if(Learn482::enabled())shape.learn.note(Learn482::frame.load(std::memory_order_relaxed),shape.blank.empty());
            if(shape.blank.empty())return false;
            auto& p=shape.blank.back();
            if(p->device!=dst.device || p->allocator!=dst.allocator || p->image_ci!=ci)return false;
            if(Ahead483::mode.load(std::memory_order_relaxed)==3 &&
               shape.blank.size()<=shape.reserve484.target){
                ++Reserve484::consumed;
                if(Reserve484::roomMiB.load(std::memory_order_relaxed)<352)++Reserve484::consumedLate;
            }
            if(shape.fromStream[shape.blank.size()-1]){
                ++Ahead483::consumed;++Ahead483::stocked;
            }
            item=std::move(p);shape.blank.pop_back();
            --s.rawCount;s.rawBytes-=item->size_bytes;
            break;
        }
    }
    if(!item)return false;
    const auto bytes=item->size_bytes;
    dst=std::move(*item);
    dst.size_bytes=bytes;
    return true;
}
}
void Frame476(u64 tick,u64 dt,u64 made) {
    Ahead483::report(tick,made);
    const auto serial482=Learn482::frame.fetch_add(1,std::memory_order_relaxed);
    if(Learn482::enabled() && !(serial482%240)){
        std::printf("XsBalance482 totalMiss=%llu swap=%llu prepared=%llu blocked=%llu\n",
            (unsigned long long)Learn482::missed.load(),(unsigned long long)Learn482::swapped.load(),
            (unsigned long long)Learn482::prepared.load(),(unsigned long long)Learn482::blocked.load());
    }
    auto pop=[](std::atomic<u64>& x){return (unsigned long long)x.exchange(0,std::memory_order_relaxed);};
    const auto ready=pop(stats476.ready),recycled=pop(stats476.recycled),blank=pop(stats476.blank);
    const auto cold=pop(stats476.cold),other=pop(stats476.other);
    const auto coldUs=pop(stats476.coldUs),otherUs=pop(stats476.otherUs);
    const auto built=pop(stats476.built),lost=pop(stats476.lost);
#ifndef FIRST480_TEST
    if(made>=48 || (tick%120==0 && First480::armed.load(std::memory_order_relaxed))){
        auto total=[](const auto& x){return (unsigned long long)x.load(std::memory_order_relaxed);};
        std::printf("XsFirst480 tick=%llu totalArmed=%llu totalSkipped=%llu totalRetained=%llu busy=%llu\n",
            (unsigned long long)tick,total(First480::armed),total(First480::saved),
            total(First480::kept),total(First480::collisions));
    }
#endif
    if(made>=48 || (dt>=24000 && (cold || other || blank)))
        std::printf("XsBurst476 tick=%llu dt=%llu made=%llu ready=%llu recycled=%llu blank=%llu freshBC=%llu freshBC_us=%llu freshOther=%llu other_us=%llu added=%llu refused=%llu\n",
            (unsigned long long)tick,(unsigned long long)dt,(unsigned long long)made,
            ready,recycled,blank,cold,coldUs,other,otherUs,built,lost);
}
bool Prepare476(Vulkan::Runtime& rt,u64 room,bool valid) {
    auto& s=Stock();
    const bool high=bb_gc_objects_high.load(std::memory_order_relaxed);
    const unsigned oldCap=room<320_MB?0:room<352_MB?8:room<384_MB?12:16;
    const u64 cap=(!valid || high)?0:xs506_texture(room>>20,oldCap)*1_MB;
    std::unique_ptr<UniqueImage> drop;
    vk::ImageCreateInfo key{};
    size_t ix=0;
    bool directed=false,stream=false;
    {
        std::unique_lock guard{s.lock,std::try_to_lock};
        if(!guard || s.owner!=&rt)return false;
        xs506_held(XS506_IMAGE,(unsigned)((s.rawBytes+s.bytes+1023)>>10));
        const bool protect=Ahead483::mode.load(std::memory_order_relaxed)==3 && Learn482::enabled();
        if(protect){
            Reserve484::roomMiB.store(room>>20,std::memory_order_relaxed);
            if(room<352_MB)++Reserve484::skipLow;
            s.plan484.assign(s.shapes,Ahead483::serial.load(std::memory_order_relaxed));
        }
        if(s.rawCount && (s.rawBytes+s.bytes>cap || !cap)) {
            if(protect){
                const auto j=Reserve484::trim(s.shapes);
                if(j==s.shapes.size())return false;
                auto& shape=s.shapes[j];
                if(shape.blank.size()>shape.reserve484.target)++Reserve484::trimOther;
                else ++Reserve484::trimLast;
                drop=std::move(shape.blank.back());shape.blank.pop_back();
                --s.rawCount;s.rawBytes-=drop->size_bytes;
                return s.rawCount && s.rawBytes+s.bytes>cap;
            }
            for(auto& x:s.shapes)if(!x.blank.empty()){
                drop=std::move(x.blank.back());x.blank.pop_back();
                --s.rawCount;s.rawBytes-=drop->size_bytes;
                return s.rawCount && s.rawBytes+s.bytes>cap;
            }
            return false;
        }
        if(room<352_MB || !cap || !Enabled472() ||
           Stream475::priorUs.load(std::memory_order_relaxed)>21000 ||
           std::chrono::steady_clock::now()<s.sleep476)return false;
        const bool full=s.rawCount>=192 || s.count+s.rawCount>=255 ||
                        s.bytes+s.rawBytes+256_KB>cap;
        if(Learn482::enabled()){
            const auto lf=Learn482::frame.load(std::memory_order_relaxed);
            const auto plan=protect?Learn482::choose484(s.shapes,lf,full):Learn482::choose(s.shapes,lf);
            if(plan.need){
                auto& want=s.shapes[plan.pick];
                if(!want.key.pQueueFamilyIndices && Shape472(want.key)){
                    if(full){
                        // Release one unused blank this slice. The destructor
                        // runs outside the mutex. No active or recycled texture
                        // is touched. Recheck pressure before replacing it.
                        if(!plan.surplus){++Learn482::blocked;return false;}
                        auto& list=s.shapes[plan.donor].blank;
                        drop=std::move(list.back());list.pop_back();
                        --s.rawCount;s.rawBytes-=drop->size_bytes;
                        if(plan.stream)++Ahead483::trades;
                        ++Learn482::swapped;
                        return true;
                    }
                    key=want.key;ix=plan.pick;directed=true;stream=plan.stream;
                }
            }
        }
        if(full)return false;
        u64 best=directed?1:0;
        for(size_t n=0;!directed && n<s.shapes.size();++n) {
            auto& x=s.shapes[n];
            if(x.demand<3 || x.key.pQueueFamilyIndices || !Shape472(x.key))continue;
            const u64 age=s.requests-x.lastRequest;
            if(age>2048)continue;
            const auto have=x.ready.size()+x.blank.size();
            const u64 limit=std::min<u64>(192,2+x.demand/2);
            if(have>=limit)continue;
            const u64 score=(std::min(512u,x.demand)+16ull*x.misses475)*65536ull/
                            ((1+have)*(1+age/128));
            if(score>best){best=score;key=x.key;ix=n;}
        }
        if(!best)return false;
    }
    const auto& inst=rt.GetInstance();
    if(!xs506_claim(XS506_IMAGE,256,room>>20))return false;
    auto fresh=std::make_unique<UniqueImage>(inst.GetDevice(),inst.GetAllocator());
    {
        struct Saved {
            bool speculative=xs_speculative,shared=bb_image_shareable;
            ~Saved(){xs_speculative=speculative;bb_image_shareable=shared;}
        } saved;
        xs_speculative=true;bb_image_shareable=true; // VMA NEVER_ALLOCATE, no pressure retry
        fresh->Create(key);
    }
    std::scoped_lock guard{s.lock};
    if(s.owner!=&rt || ix>=s.shapes.size() || s.shapes[ix].key!=key)return false;
    if(!*fresh || !fresh->size_bytes || fresh->size_bytes>256_KB) {
        stats476.lost.fetch_add(1,std::memory_order_relaxed);
        s.sleep476=std::chrono::steady_clock::now()+std::chrono::milliseconds(150);
        return false;
    }
    // A render-thread refill can be outside the lock with one slot in flight.
    if(s.rawBytes+s.bytes+fresh->size_bytes>cap || s.rawCount+s.count>=255 ||
       s.rawBytes+s.bytes+fresh->size_bytes+256_KB>16_MB ||
       bb_gc_objects_high.load(std::memory_order_relaxed))return false;
    auto& x=s.shapes[ix];
    const auto size=fresh->size_bytes;
    const auto unitCost=x.reserve484.cost;
    x.reserve484.observe(size);
    if(x.reserve484.cost!=unitCost){x.reserve484.target=0;s.plan484.last=0;}
    if(stream){++Ahead483::forecasts;++Ahead483::preloaded;}
    if(x.blank.size()<x.reserve484.target)++Reserve484::made;
    x.fromStream.set(x.blank.size(),stream);
    x.blank.push_back(std::move(fresh));
    ++s.rawCount;s.rawBytes+=size;++s.created476;
    if(directed)++Learn482::prepared;
    stats476.built.fetch_add(1,std::memory_order_relaxed);
    if(x.misses475)--x.misses475;
    return true;
}
