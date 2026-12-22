// SPDX-License-Identifier: GPL-2.0-or-later
// Included in vk_pipeline_common.cpp inside Vulkan. The recorder only receives
// immutable payloads and distinct sets. No game buffer, image or view is retained.
namespace Draw485 {
using Plan=Compact::Plan;
using Binding=Compact::Binding;
using Write=vk::WriteDescriptorSet;
using BufferInfo=vk::DescriptorBufferInfo;
using ImageInfo=vk::DescriptorImageInfo;
constexpr unsigned perPool=256, maxPools=24, maxSets=perPool*maxPools;
constexpr unsigned maxLayouts=4096;
constexpr unsigned limitBuffers=4096,limitImages=3072,limitSamplers=2048;

static bool enabled(){
    static const bool on=[]{
        const char* native=std::getenv("BB_XS_NATIVE_60");
        bool enable=native && native[0]=='1' && !native[1];
        if(const auto* dir=std::getenv("BB_GPU_USER_DIR");dir && *dir){
            if(auto* f=std::fopen((std::string(dir)+"\\draw-binding485.txt").c_str(),"rb")){
                const int c=std::fgetc(f);std::fclose(f);
                enable=enable && c=='1';
            }
        }
        std::printf("XsDraw485 active=%u native60=%u maxSets=%u\n",unsigned(enable),
                    unsigned(native&&native[0]=='1'),maxSets);
        return enable;
    }();
    return on;
}

// One queue per live pipeline and exact layout. A slot is removed from the
// front only when the scheduler has already observed GPU completion.
struct Slot {vk::DescriptorSet set{};u64 tick{};unsigned next{};};
struct Lane {
    const Pipeline* key{};
    vk::DescriptorSetLayout layout{};
    unsigned head{},tail{};
};
struct Bank {
    vk::Device device{};
    DescriptorHeap* owner{};
    Scheduler* scheduler{};
    std::array<vk::DescriptorPool,maxPools> pools{};
    std::array<Slot,maxSets+1> slots{};
    std::array<Lane,maxLayouts> lanes{};
    unsigned count=0,pageCount=0,used=0,buffers=0,images=0,samplers=0;
    unsigned long long asks=0,hits=0,misses=0,busy=0,declined=0,failed=0,blocked=0;
    u64 backoff=0,lastTick=0;
    std::mutex guard;

    Lane* laneFor(const Pipeline* key,vk::DescriptorSetLayout layout,bool make){
        const unsigned idx=(u64(key)>>4)*0x9e3779b97f4a7c15ull>>(64-12);
        Lane* vacant=nullptr;
        for(unsigned n=0;n<12;++n){
            auto& lane=lanes[(idx+n)&(maxLayouts-1)];
            if(lane.key==key)return lane.layout==layout||!make?&lane:nullptr;
            if(!lane.key&&!vacant)vacant=&lane;
        }
        if(make && vacant){vacant->key=key;vacant->layout=layout;return vacant;}
        return nullptr;
    }
    void forget(const Pipeline* p){
        std::lock_guard lock(guard);
        // Detached sets remain in the fixed-capacity heap until shutdown.
        // Even an immediately recycled Pipeline address gets a fresh queue.
        if(auto* lane=laneFor(p,{},false))*lane={};
    }
    void release(DescriptorHeap* heap){
        std::lock_guard lock(guard);
        if(heap!=owner)return;
        for(unsigned i=0;i<pageCount;++i)device.destroyDescriptorPool(pools[i]);
        owner=nullptr;scheduler=nullptr;device=nullptr;
        lanes.fill(Lane{});slots.fill(Slot{});pools.fill(vk::DescriptorPool{});
        count=pageCount=used=buffers=images=samplers=0;
        asks=hits=misses=busy=declined=failed=blocked=0;backoff=lastTick=0;
    }
    bool grow(u64 tick){
        if(pageCount==maxPools || tick<backoff)return false;
        const auto mem=BbProcessMemory::Get();
        if(mem.app_info_valid && mem.available_commit<(320ull<<20)){
            ++blocked;backoff=tick+120;return false;
        }
        const std::array<vk::DescriptorPoolSize,3> sizes{{
            {vk::DescriptorType::eStorageBuffer,limitBuffers},
            {vk::DescriptorType::eSampledImage,limitImages},
            {vk::DescriptorType::eSampler,limitSamplers}}};
        const vk::DescriptorPoolCreateInfo info{.maxSets=perPool,.poolSizeCount=u32(sizes.size()),.pPoolSizes=sizes.data()};
        const auto status=device.createDescriptorPool(&info,nullptr,&pools[pageCount]);
        if(status!=vk::Result::eSuccess){++failed;backoff=tick+240;return false;}
        ++pageCount;used=buffers=images=samplers=0;return true;
    }
    unsigned allocate(const Plan& plan,unsigned numSamplers,u64 tick){
        const auto tex=plan.ni-numSamplers;
        if(count>=maxSets || tick<backoff)return 0;
        if(!pageCount || used>=perPool || buffers+plan.nb>limitBuffers ||
           images+tex>limitImages || samplers+numSamplers>limitSamplers)
            if(!grow(tick))return 0;
        const vk::DescriptorSetAllocateInfo info{.descriptorPool=pools[pageCount-1],
            .descriptorSetCount=1,.pSetLayouts=&plan.layout};
        vk::DescriptorSet set{};
        const auto status=device.allocateDescriptorSets(&info,&set);
        if(status!=vk::Result::eSuccess){
            ++failed;used=perPool;backoff=tick+240;return 0;
        }
        ++used;buffers+=plan.nb;images+=tex;samplers+=numSamplers;
        slots[++count].set=set;return count;
    }
    vk::DescriptorSet acquire(const Pipeline* p,const Plan& plan,unsigned nSamplers,
                              DescriptorHeap& heap,Scheduler& sched,vk::Device dev){
        std::unique_lock lock(guard,std::try_to_lock);
        if(!lock)return {};
        if(!owner){owner=&heap;device=dev;scheduler=&sched;}
        if(owner!=&heap || device!=dev || scheduler!=&sched)return {};
        auto* sem=sched.GetWorkSemaphore();
        const auto tick=sem->CurrentTick(),done=sem->KnownGpuTick();
        if(!tick || done>=tick || tick<lastTick)return {};
        lastTick=tick;
        auto* lane=laneFor(p,plan.layout,true);
        if(!lane)return {};
        if(++asks==1 || (asks&65535)==0)
            std::printf("XsDraw485 tick=%llu requests=%llu reuse=%llu allocated=%u pools=%u busy=%llu fallback=%llu pressure=%llu errors=%llu\n",
               (unsigned long long)BbProcessMemory::TickMilliseconds(),asks-1,hits,count,pageCount,busy,declined,blocked,failed);
        unsigned i=lane->head;
        if(i && slots[i].tick<=done){
            lane->head=slots[i].next;
            if(!lane->head)lane->tail=0;
            ++hits;
        }else{
            if(i)++busy;
            i=allocate(plan,nSamplers,tick);
            if(!i){++declined;return {};}
            ++misses;
        }
        auto& slot=slots[i];
        slot.next=0;slot.tick=tick;
        if(lane->tail)slots[lane->tail].next=i;
        else lane->head=i;
        lane->tail=i;
        return slot.set;
    }
};
static Bank bank;
void Release(DescriptorHeap* heap){bank.release(heap);}
bool Bind(const Binding& b,Scheduler& scheduler,const Instance& instance,DescriptorHeap& heap,
          vk::DescriptorSetLayout layout,const Shader::PushData& push){
    if(!b.packed || !b.plan || !scheduler.IsRecordingDeferred() ||
       !Crowd::Deferred() || !enabled())return false;
    const auto& plan=*b.plan;
    const auto device=instance.GetDevice();
    if(!plan.total || plan.total>Plan::Max || plan.nb!=b.buffers.size() ||
       plan.ni!=b.images.size() || plan.total!=plan.nb+plan.ni ||
       plan.layout!=layout || plan.pipe!=b.pipeline->GetLayout() ||
       !plan.handle || plan.owner!=device || b.pipeline->IsCompute())return false;
    unsigned samplers=0;
    for(const auto& im:b.images){
        if(!im.imageView && !im.sampler)return false;
        samplers+=bool(im.sampler);
    }
    // This is the same checked, single-element graphics layout that Compact
    // learned. It excludes storage images, arrays, null views and mip overrides.
    const auto set=bank.acquire(b.pipeline,plan,samplers,heap,scheduler,device);
    if(!set)return false;
    const size_t descriptors=plan.total*sizeof(Write);
    const size_t size=descriptors+b.buffers.size_bytes()+b.images.size_bytes();
    auto* bytes=static_cast<unsigned char*>(scheduler.AllocateRecordPayload(size,alignof(Write)));
    if(!bytes)return false;
    auto* dst=reinterpret_cast<Write*>(bytes);
    auto* buffers=reinterpret_cast<BufferInfo*>(bytes+descriptors);
    auto* images=reinterpret_cast<ImageInfo*>(buffers+plan.nb);
    if(plan.nb)std::memcpy(buffers,b.buffers.data(),b.buffers.size_bytes());
    if(plan.ni)std::memcpy(images,b.images.data(),b.images.size_bytes());
    for(unsigned i=0;i<plan.total;++i){
        const auto& f=plan.field[i];
        Write w{.dstSet=set,.dstBinding=i,.descriptorCount=1,.descriptorType=f.type};
        if(f.type==vk::DescriptorType::eStorageBuffer)w.pBufferInfo=buffers+f.slot;
        else w.pImageInfo=images+f.slot;
        std::memcpy(dst+i,&w,sizeof(w));
    }
    const std::span<const Write> writes{dst,plan.total};
    ++Crowd::stats.descs;
    scheduler.Record([device,pipe=plan.pipe,push,set,writes](vk::CommandBuffer cmd){
        cmd.pushConstants(pipe,AllGraphicsStageBits,0u,sizeof(push),&push);
        device.updateDescriptorSets(writes,{});
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics,pipe,0,set,{});
    });
    return true;
}
}
