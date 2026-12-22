// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdlib>
#include <memory>
#include <mutex>
#include <unordered_map>
#include "crowd.h"

namespace Vulkan::Compact {
// Compact graphics and ordinary writes (including compute) share a
// DescriptorHeap. The heap, its layout cache and its pool queue have one
// allocator thread at a time. Read the runtime policy once for both paths.
inline bool DeferUpdates() {
    static const bool defer_updates = [] {
        const char* flag = std::getenv("BB_DEFER_DESCRIPTOR_UPDATES");
        return flag && flag[0] == '1';
    }();
    return defer_updates;
}

using Buffer=vk::DescriptorBufferInfo;
using Image=vk::DescriptorImageInfo;
using Type=vk::DescriptorType;
using Writes=Pipeline::DescriptorWrites;
static_assert(sizeof(Buffer)==sizeof(Image) && alignof(Buffer)==alignof(Image));
struct Plan {
    static constexpr unsigned Max=64;
    unsigned total=0,nb=0,ni=0;
    VkDevice owner{};
    VkDescriptorUpdateTemplate handle{};
    vk::DescriptorSetLayout layout{};
    vk::PipelineLayout pipe{};
    struct Field {Type type; unsigned slot;};
    Field field[Max];
    ~Plan(){
        if(handle)VULKAN_HPP_DEFAULT_DISPATCHER.vkDestroyDescriptorUpdateTemplate(owner,handle,nullptr);
    }
};
// Lifetime follows the pipeline layout. The per-thread cache holds
// non-owning pointers and is invalidated before pipeline destruction.
inline std::atomic<uint64_t> generation{1};
inline std::mutex ownership;
inline std::unordered_map<const Pipeline*,std::unique_ptr<Plan>> plans;
inline void Forget(const Pipeline* p){
    std::scoped_lock lock(ownership);
    if(plans.contains(p)){
        generation.fetch_add(1,std::memory_order_release);
        plans.erase(p);
    }
}
struct Cell {const Pipeline* key; uint64_t stamp; Plan* plan;};
inline Cell& Slot(const Pipeline* p){
    static thread_local Cell slots[1024]{};
    return slots[((uintptr_t(p)>>4)*0x9e3779b97f4a7c15ull)>>54];
}
struct Binding {
    const Pipeline* pipeline;
    Plan* plan=nullptr;
    bool packed=false;
    std::span<const Buffer> buffers;
    std::span<const Image> images;
    Binding* parent;
    static inline thread_local Binding* active=nullptr;
    explicit Binding(const Pipeline* p):pipeline(p),parent(active){active=this;}
    ~Binding(){active=parent;}
    void Open(){
        auto& slot=Slot(pipeline);
        if(slot.stamp!=generation.load(std::memory_order_acquire) || slot.key!=pipeline)return;
        auto* found=slot.plan;
        if(!found || !found->handle || found->pipe!=pipeline->GetLayout())return;
        plan=found;
        static thread_local unsigned turns=0;
        packed=!(Crowd::Measuring() && !(++turns&63));
    }
    void Data(std::span<const Buffer> b,std::span<const Image> i){
        buffers=b;images=i;
    }
    bool Check(const Plan& x,const Writes& w) const {
        if(w.size()!=x.total || x.nb!=buffers.size() || x.ni!=images.size()) return false;
        for(unsigned i=0;i<x.total;++i){
            const auto& slot=x.field[i]; const auto& v=w[i];
            if(v.dstBinding!=i || v.dstArrayElement || v.pNext || v.pTexelBufferView ||
               v.descriptorCount!=1 || v.descriptorType!=slot.type) return false;
            if(slot.type==Type::eStorageBuffer) {
                if(v.pBufferInfo!=buffers.data()+slot.slot || v.pImageInfo)return false;
            }else if(v.pImageInfo!=images.data()+slot.slot || v.pBufferInfo)return false;
        }
        return true;
    }
    void Restore(Writes& w) const {
        if(!packed)return;
        auto& x=*plan;
        ASSERT(x.nb==buffers.size() && x.ni==images.size());
        w.clear();w.resize(x.total);
        for(unsigned i=0;i<x.total;++i) {
            auto& v=w[i];
            const auto& slot=x.field[i];
            v.dstBinding=i;v.descriptorCount=1;v.descriptorType=slot.type;
            if(slot.type==Type::eStorageBuffer)v.pBufferInfo=buffers.data()+slot.slot;
            else v.pImageInfo=images.data()+slot.slot;
        }
    }
    // First use records only the binding layout and offsets into the two
    // tightly packed arrays. A plan holds no draw-specific resource handles.
    void Learn(vk::Device device,vk::DescriptorSetLayout layout,const Writes& w) const {
        auto& slot=Slot(pipeline);
        const uint64_t epoch=generation.load(std::memory_order_acquire);
        if(slot.key==pipeline && slot.stamp==epoch)return;
        std::scoped_lock lock(ownership);
        auto& item=plans[pipeline];
        slot={pipeline,generation.load(std::memory_order_acquire),item.get()};
        if(item)return;
        item=std::make_unique<Plan>(); auto& x=*item;
        auto& dispatch=VULKAN_HPP_DEFAULT_DISPATCHER;
        if(!dispatch.vkCreateDescriptorUpdateTemplate || !dispatch.vkUpdateDescriptorSetWithTemplate ||
           !dispatch.vkDestroyDescriptorUpdateTemplate || w.empty() || w.size()>Plan::Max)return;
        for(auto* stage:pipeline->GetStages()){
            if(!stage)continue;
            if(x.total+stage->buffers.size()+stage->images.size()+stage->samplers.size()>Plan::Max)return;
            for(size_t i=0;i<stage->buffers.size();++i)
                x.field[x.total++]={Type::eStorageBuffer,x.nb++};
            for(const auto& im:stage->images){
                if(im.is_written || im.mip_fallback_mode!=Shader::MipStorageFallbackMode::None)return;
                x.field[x.total++]={Type::eSampledImage,x.ni++};
            }
            for(size_t i=0;i<stage->samplers.size();++i)
                x.field[x.total++]={Type::eSampler,x.ni++};
        }
        if(!Check(x,w))return;
        VkDescriptorUpdateTemplateEntry fields[Plan::Max];
        for(unsigned i=0;i<x.total;++i){
            const auto& f=x.field[i];
            const size_t n=f.slot+(f.type==Type::eStorageBuffer?0:x.nb);
            fields[i]={i,0,1,VkDescriptorType(f.type),n*sizeof(Buffer),sizeof(Buffer)};
        }
        VkDescriptorUpdateTemplateCreateInfo ci{};
        ci.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_UPDATE_TEMPLATE_CREATE_INFO;
        ci.templateType=VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_DESCRIPTOR_SET;
        ci.descriptorSetLayout=layout;
        ci.descriptorUpdateEntryCount=x.total;
        ci.pDescriptorUpdateEntries=fields;
        x.owner=device;x.pipe=pipeline->GetLayout();x.layout=layout;
        VkDescriptorUpdateTemplate handle{};
        if(dispatch.vkCreateDescriptorUpdateTemplate(device,&ci,nullptr,&handle)!=VK_SUCCESS)return;
        x.handle=handle;
        slot.plan=&x;
    }
    bool Run(Scheduler& scheduler,const Instance& instance,DescriptorHeap& heap,
             vk::DescriptorSetLayout layout,Writes& w,const Shader::PushData& push){
        const auto device=instance.GetDevice();
        if(!plan){
            Learn(device,layout,w);
            return false;
        }
        const auto& x=*plan;
        if(!packed) {
            ++Crowd::stats.extra[7];
            if(!Check(x,w)){
                ++Crowd::stats.extra[8];
                std::printf("XsVerify descriptor layout mismatch\n");
            }
            return false;
        }
        ++Crowd::stats.extra[5];
        if(x.nb!=buffers.size() || x.ni!=images.size() || x.layout!=layout ||
           !scheduler.IsRecordingDeferred())return false;
        // The guest's null image descriptors must take the original dynamic
        // path, which suppresses writes for statically null shader resources.
        for(const auto& v:images)if(!v.imageView && !v.sampler)return false;
        const auto bytes=buffers.size_bytes()+images.size_bytes();
        auto* data=static_cast<unsigned char*>(scheduler.AllocateRecordPayload(bytes,alignof(Buffer)));
        if(!data)return false;
        if(!buffers.empty())std::memcpy(data,buffers.data(),buffers.size_bytes());
        if(!images.empty())std::memcpy(data+buffers.size_bytes(),images.data(),images.size_bytes());
        // When ordinary writes allocate immediately, reserve this set here
        // too. Only the update and bind then run on the recorder. Submit
        // still drains the recorder before advancing the retirement tick.
        const bool on_recorder = DeferUpdates() && Crowd::Deferred();
        const auto set = on_recorder ? vk::DescriptorSet{} : heap.Commit(layout);
        ++Crowd::stats.extra[6];
        ++Crowd::stats.descs;
        scheduler.Record([data,device,set,heap=&heap,layout,pipe=x.pipe,handle=x.handle,push](vk::CommandBuffer cmd){
            const auto dst=set?set:heap->Commit(layout);
            cmd.pushConstants(pipe,AllGraphicsStageBits,0u,sizeof(push),&push);
            VULKAN_HPP_DEFAULT_DISPATCHER.vkUpdateDescriptorSetWithTemplate(device,dst,handle,data);
            cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics,pipe,0,dst,{});
        });
        return true;
    }
};
inline bool Skip(){
    return Binding::active && Binding::active->packed && Binding::active->buffers.data()==nullptr && Binding::active->images.data()==nullptr;
}
}
