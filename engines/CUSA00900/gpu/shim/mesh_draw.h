// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "crowd.h"
#include <array>
#include <memory>

namespace VideoCore {
bool TouchMeshes(const BufferCache*,Vulkan::Scheduler&,Crowd::Ticket&);
}

namespace Vulkan::MeshDraw {
// Geometry in MeshStore is immutable. Only cache commands whose complete input
// (including the index buffer) was returned by that store. Mutable streams,
// dense aliases, motion vectors and captures stay on the general path.
constexpr unsigned N=10;
struct Key {
    const GraphicsPipeline *pipe;
    vk::Pipeline handle;
    VAddr address;
    u32 count,width,base,step0,step1,n;
    bool operator==(const Key&) const = default;
};
struct Read {
    const VideoCore::Buffer* buffer;
    u64 offset,size;
};
struct Result {
    std::array<vk::Buffer,N> buffers;
    std::array<u64,N> offsets,sizes,strides;
    std::array<vk::VertexInputAttributeDescription2EXT,N> attributes;
    std::array<vk::VertexInputBindingDescription2EXT,N> bindings;
    const VideoCore::Buffer* ib;
    u64 ibOffset,last;
    Read reads[Crowd::Ticket::MaxRanges-1];
    unsigned char which[N];
};
struct Entry {
    Key key{};
    AmdGpu::Buffer sharps[N];
    Crowd::Ticket ticket;
    u64 mapping;
    bool small=false;
    Result out;
};
struct Pair {
    Entry e[2];
    unsigned next=0;
};
// The entry belongs to this recording thread; neither the cell nor
// guest memory is referenced by the asynchronous Vulkan callback.
inline void Emit(Scheduler& scheduler,const void* saved,vk::Buffer index,u64 off,
                 vk::IndexType type,bool extended) {
    auto& e=*static_cast<const Entry*>(saved);
    auto& a=e.out;
    const auto n=e.key.n;
    scheduler.ReserveRecordData(n*(sizeof(vk::Buffer)+3*sizeof(vk::DeviceSize))+128);
    auto handles=scheduler.RecordData(std::span<const vk::Buffer>(a.buffers.data(),n));
    auto offsets=scheduler.RecordData(std::span<const u64>(a.offsets.data(),n));
    if(extended){
        auto sizes=scheduler.RecordData(std::span<const u64>(a.sizes.data(),n));
        auto strides=scheduler.RecordData(std::span<const u64>(a.strides.data(),n));
        scheduler.Record([=](vk::CommandBuffer cmd){
            cmd.bindVertexBuffers2(0,n,handles.data(),offsets.data(),sizes.data(),strides.data());
            cmd.bindIndexBuffer(index,off,type);
        });
    }else{
        scheduler.Record([=](vk::CommandBuffer cmd){
            cmd.bindVertexBuffers(0,n,handles.data(),offsets.data());
            cmd.bindIndexBuffer(index,off,type);
        });
    }
}
struct Attempt {
    Entry* dst=nullptr;
    Key key;
    u64 mapping;
    bool verify=false;
    Crowd::Ticket pending;
    Crowd::Ticket* outer=Crowd::recording;
    ~Attempt(){Crowd::recording=outer;}
    template<class Prefix,class VB,class Reads,class Regs,class Cache,class Runtime>
    bool Resolve(Prefix* prefix, const GraphicsPipeline* pipe, VB& v, Reads& reads,
            const Regs& regs, Cache& cache, Scheduler& scheduler, Runtime& runtime,
            bool dynamic, bool& barrier) {
        auto& stats=Crowd::stats;
        if(Crowd::disabled || !prefix || !prefix->eligible || prefix->checked || outer)return false;
        const auto& fetch=pipe->GetFetchShader();
        if(!fetch || fetch->attributes.empty() || fetch->attributes.size()>N)return false;
        const auto n=unsigned(fetch->attributes.size());
        const auto& vs=pipe->GetStage(Shader::SwStage::Vertex);
        const auto width=regs.index_buffer_type.index_type==AmdGpu::IndexType::Index16?2u:4u;
        const auto at=regs.index_base_address.template Address<VAddr>()+u64(prefix->start)*width;
        key={pipe,pipe->Handle(),at,u32(regs.num_indices),width,u32(GetDrawOffsets(regs,vs,fetch).first),
             u32(regs.vgt_instance_step_rate_0),u32(regs.vgt_instance_step_rate_1),n};
        mapping=xs_map_generation();
        if(mapping&1)return false;
        ++stats.eligible;
        static thread_local std::unique_ptr<Pair[]> cacheTable{new Pair[2048]};
        const auto hash=(at^(at>>22)^(uintptr_t(pipe)>>4)^(u64(key.count)<<25))*0x9e3779b97f4a7c15ull;
        auto& bucket=cacheTable[hash>>53];
        for(auto& p:bucket.e) {
            if(!(p.key==key) || (p.small && !Crowd::Test(32768)))continue;
            bool ok=true;
            for(unsigned i=0;i<n;++i) {
                const auto raw=fetch->attributes[i].GetSharp(vs);
                if(std::memcmp(&raw,&p.sharps[i],sizeof raw)){ok=false;break;}
            }
            if(!ok)continue;
            dst=&p;
            // Check for unmaps, changes to the index/vertex data, and retirement
            // before accessing any pointer. Refresh the submission lifetime too.
            if(p.mapping!=mapping || cache.IsRegionGpuModified(at,u64(key.count)*width) ||
               !VideoCore::TouchMeshes(&cache,scheduler,p.ticket) || xs_map_generation()!=mapping) {
                ++stats.stale;
                break;
            }
            static thread_local unsigned sequence=0;
            if(Crowd::Measuring() && !(++sequence&127)) {verify=true;break;}
            const auto& a=p.out;
            prefix->checked=prefix->use=prefix->valid=prefix->packed=true;
            prefix->index=a.ib;
            prefix->address=at;
            prefix->bytes=key.count*width;
            prefix->packed_offset=a.ibOffset;
            prefix->last=a.last;
            VideoCore::MeshUploads::held_index=&prefix->index;
            if(!dynamic){
                // Ranges are *all* covered by immutable, CPU-filled MeshStore
                // slabs. No other use of these buffers can be a GPU write.
                // Touch() already accounted for lifetime through this tick.
                prefix->immutable=&p;
                ++stats.hit;
                ++stats.extra[1];
                return true;
            }
            if(dynamic){
                v.attributes.assign(a.attributes.data(),a.attributes.data()+n);
                v.bindings.assign(a.bindings.data(),a.bindings.data()+n);
            }
            v.host_buffers.assign(a.buffers.data(),a.buffers.data()+n);
            v.host_offsets.assign(a.offsets.data(),a.offsets.data()+n);
            v.host_sizes.assign(a.sizes.data(),a.sizes.data()+n);
            v.host_strides.assign(a.strides.data(),a.strides.data()+n);
            v.num_buffers=n;
            for(unsigned i=0;i+1<p.ticket.count;i++){
                const auto& r=a.reads[i];
                barrier |= runtime.IsBufferAccessed(r.buffer,r.offset,r.size);
                reads.emplace_back(r.buffer,r.offset,r.size);
            }
            for(unsigned i=0;i<n;i++)
                VideoCore::BindingMoves::VertexSlot(i,a.which[i]==255?~u32{0}:a.which[i]);
            ++stats.hit;
            return true;
        }
        if(!dst)dst=&bucket.e[bucket.next++ & 1];
        Crowd::recording=&pending;
        return false;
    }
    template<class Prefix,class VB,class Reads,class Raw,class Ranges>
    void Commit(Prefix* prefix,const VB& v,const Reads& reads,const Raw& raw,
                const Ranges& ranges,bool dynamic) {
        if(!dst)return;
        Crowd::recording=outer;
        const unsigned n=key.n;
        if(!prefix->use || !prefix->packed || !prefix->valid || raw.size()!=n ||
           v.num_buffers!=n || ranges.empty() || ranges.size()!=reads.size() ||
           pending.count>Crowd::Ticket::MaxRanges || pending.count!=1+ranges.size() ||
           pending.parts[0].address!=key.address || xs_map_generation()!=mapping ||
           (dynamic && (v.attributes.size()!=n || v.bindings.size()!=n)))return;
        for(unsigned i=0;i<ranges.size();++i)
            if(pending.parts[1+i].address!=ranges[i].base_address ||
               pending.parts[1+i].bytes<ranges[i].end_address-ranges[i].base_address)return;
        auto& a=dst->out;
        if(verify) {
            ++Crowd::stats.validate;
            bool equal=a.ib==prefix->index && a.ibOffset==prefix->packed_offset &&
                       a.last==prefix->last && dst->ticket.count==pending.count;
            for(unsigned i=0;i<n;i++){
                equal &= a.buffers[i]==v.host_buffers[i] && a.offsets[i]==v.host_offsets[i] &&
                         a.sizes[i]==v.host_sizes[i] && a.strides[i]==v.host_strides[i];
                if(dynamic)equal &= a.attributes[i]==v.attributes[i] && a.bindings[i]==v.bindings[i];
            }
            if(!equal){
                ++Crowd::stats.bad;
                Crowd::disabled=true;
                std::printf("XsVerify geometry disabled: ib=%u offset=%u highest=%u stamp=%u\n",
                    a.ib!=prefix->index,a.ibOffset!=prefix->packed_offset,a.last!=prefix->last,
                    dst->ticket.count!=pending.count);
            }
        }
        dst->key.pipe=nullptr;
        for(unsigned i=0;i<n;++i) {
            a.which[i]=255;
            if(!raw[i].base_address || !raw[i].GetSize())continue;
            for(unsigned j=0;j<ranges.size();++j)
                if(raw[i].base_address>=ranges[j].base_address && raw[i].base_address<ranges[j].end_address) {
                    a.which[i]=static_cast<unsigned char>(j);break;
                }
            if(a.which[i]==255)return;
        }
        for(unsigned i=0;i<reads.size();++i)
            a.reads[i]={reads[i].buffer,reads[i].offset,reads[i].size};
        a.ib=prefix->index;a.ibOffset=prefix->packed_offset;a.last=prefix->last;
        std::copy_n(raw.data(),n,dst->sharps);
        if(dynamic){
            std::copy_n(v.attributes.data(),n,a.attributes.begin());
            std::copy_n(v.bindings.data(),n,a.bindings.begin());
        }
        std::copy_n(v.host_buffers.data(),n,a.buffers.begin());
        std::copy_n(v.host_offsets.data(),n,a.offsets.begin());
        std::copy_n(v.host_sizes.data(),n,a.sizes.begin());
        std::copy_n(v.host_strides.data(),n,a.strides.begin());
        // Distinguish the two gates even for an already retained large
        // backing allocation used for a much smaller draw.
        bool large=false;
        for(const auto& guest:raw)large|=guest.base_address && guest.GetSize()>=16384;
        dst->small=!large;
        for(const auto& span:ranges)
            dst->small|=(span.end_address-span.base_address)<=16384;
        dst->mapping=mapping;
        dst->ticket=pending;
        dst->key=key;
        ++Crowd::stats.save;
    }
};
}
