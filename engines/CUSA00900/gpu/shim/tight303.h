// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "packet289.h"
namespace Vulkan::Tight {
using Key=MeshDraw::Key;
constexpr unsigned N=MeshDraw::N;
using Block=MeshDraw::Packed289<vk::Buffer,u64,N>;
// Only ordinary immutable draws live here. Dynamic inputs, mutable aliases,
// unproven ranges, capture and motion passes use the general path.
struct alignas(64) Entry {
    Key key;
    u64 mapping;
    AmdGpu::Buffer sharps[N];
    const VideoCore::Buffer* ib;
    u64 offset,last;
    Crowd::Ticket ticket;
    Block bindings;
};
struct alignas(64) Tags {
    u64 hash[4]{};
    unsigned replace=0;
};
struct Pool {
    Tags tags[1024];
    Entry table[4096];
};
// Keep the entire queued payload independent of eviction. The non-deferred
// case records immediately and needs no temporary staging or ownership.
inline void Emit(Scheduler& s,const void* saved,vk::Buffer index,u64 offset,vk::IndexType type,bool extended){
    const auto& item=*static_cast<const Entry*>(saved);
    unsigned n=item.key.n,bytes=Block::Space(n,extended);
    auto* copy=static_cast<std::byte*>(s.AllocateRecordPayload(bytes,alignof(Block)));
    if(!copy){
        s.Record([=,owned=item.bindings](vk::CommandBuffer cmd){
            Block::Bind(cmd,owned.bytes,n,extended);
            cmd.bindIndexBuffer(index,offset,type);
        });
        return;
    }
    std::memcpy(copy,item.bindings.bytes,bytes);
    s.Record([=](vk::CommandBuffer cmd){
        Block::Bind(cmd,copy,n,extended);
        cmd.bindIndexBuffer(index,offset,type);
    });
}
struct Attempt {
    Entry* slot=nullptr;
    Tags* tags=nullptr;
    unsigned bin=0;
    Key key;
    u64 mapping,hash;
    bool verify=false;
    Crowd::Ticket* outer=Crowd::recording;
    ~Attempt(){Crowd::recording=outer;}
    // The old path zeroed a 5-range ticket on every hit. Build it only
    // when we take the complete slow path, on this one consuming thread.
    static Crowd::Ticket& Pending(){
        static thread_local Crowd::Ticket pending{};
        return pending;
    }
    template<class P,class V,class Regs,class Cache>
    bool Resolve(P* prefix,const GraphicsPipeline* pipe,V& v,const Regs& regs,
            Cache& cache,Scheduler& scheduler){
        if(Crowd::disabled||!prefix||!prefix->eligible||prefix->checked||outer)return false;
        const auto& fetch=pipe->GetFetchShader();
        if(!fetch||fetch->attributes.empty()||fetch->attributes.size()>N)return false;
        auto& stats=Crowd::stats;
        const auto n=unsigned(fetch->attributes.size());
        const auto& vs=pipe->GetStage(Shader::SwStage::Vertex);
        const auto width=regs.index_buffer_type.index_type==AmdGpu::IndexType::Index16?2u:4u;
        const auto at=regs.index_base_address.template Address<VAddr>()+u64(prefix->start)*width;
        key={pipe,pipe->Handle(),at,u32(regs.num_indices),width,u32(GetDrawOffsets(regs,vs,fetch).first),
            u32(regs.vgt_instance_step_rate_0),u32(regs.vgt_instance_step_rate_1),n};
        mapping=xs_map_generation();
        if(mapping&1)return false;
        ++stats.eligible;
        static thread_local std::unique_ptr<Pool> pool{new Pool{}};
        hash=((at^(at>>21)^(uintptr_t(pipe)>>4)^(u64(key.count)<<23))*UINT64_C(0x9e3779b97f4a7c15))|1;
        const unsigned k=hash>>54;
        auto& group=pool->tags[k];
        tags=&group;
        auto* base=pool->table+4*k;
        for(unsigned j=0;j<4;++j){
            if(group.hash[j]!=hash)continue;
            auto& e=base[j];
            if(!(e.key==key))continue;
            bool equal=true;
            for(unsigned i=0;i<n;++i){
                const auto sharp=fetch->attributes[i].GetSharp(vs);
                if(std::memcmp(&sharp,e.sharps+i,sizeof sharp)){equal=false;break;}
            }
            if(!equal)continue;
            bin=j;slot=&e;
            if(e.mapping!=mapping || cache.IsRegionGpuModified(at,u64(key.count)*width) ||
               !VideoCore::TouchMeshes(&cache,scheduler,e.ticket) || xs_map_generation()!=mapping){
                ++stats.stale;break;
            }
            static thread_local unsigned sequence=0;
            if(Crowd::Measuring() && !(++sequence&127)){verify=true;break;}
            prefix->checked=prefix->use=prefix->valid=prefix->packed=true;
            prefix->index=e.ib;prefix->bytes=key.count*width;prefix->address=at;
            prefix->packed_offset=e.offset;prefix->last=e.last;
            VideoCore::MeshUploads::held_index=&prefix->index;
            prefix->immutable=&e;prefix->short_mesh=true;
            ++stats.hit;++stats.extra[1];return true;
        }
        if(!slot){bin=group.replace&3u;slot=base+bin;}
        auto& pending=Pending();
        pending.count=0;
        Crowd::recording=&pending;
        return false;
    }
    template<class P,class V,class Reads,class Raw,class Ranges>
    void Commit(P* prefix,const V& v,const Reads& reads,const Raw& raw,const Ranges& ranges){
        if(!slot)return;
        Crowd::recording=outer;
        const auto& pending=Pending();
        const unsigned n=key.n;
        if(!prefix->use || !prefix->packed || !prefix->valid || raw.size()!=n ||
           v.num_buffers!=n || ranges.empty() || ranges.size()!=reads.size() ||
           pending.count>Crowd::Ticket::MaxRanges || pending.count!=1+ranges.size() ||
           pending.parts[0].address!=key.address || xs_map_generation()!=mapping)return;
        for(unsigned i=0;i<ranges.size();++i)
            if(pending.parts[1+i].address!=ranges[i].base_address ||
               pending.parts[1+i].bytes<ranges[i].end_address-ranges[i].base_address ||
               ranges[i].end_address-ranges[i].base_address<=16384)return;
        bool large=false;
        for(const auto& guest:raw){
            if(!guest.base_address||!guest.GetSize())continue;
            large|=guest.GetSize()>=16384;
            bool covered=false;
            for(const auto& r:ranges)if(guest.base_address>=r.base_address && guest.base_address<r.end_address){
                covered=true;break;
            }
            if(!covered)return;
        }
        if(!large)return;
        Block bind;
        bind.Set(n,v.host_buffers.data(),v.host_offsets.data(),v.host_sizes.data(),v.host_strides.data());
        const auto size=Block::Space(n,true);
        if(verify){
            ++Crowd::stats.validate;
            if(slot->ib!=prefix->index || slot->offset!=prefix->packed_offset ||
               slot->last!=prefix->last || slot->ticket.count!=pending.count ||
               std::memcmp(bind.bytes,slot->bindings.bytes,size)){
                ++Crowd::stats.bad;Crowd::disabled=true;
                std::puts("XsVerify tight geometry disabled");
                return;
            }
        }
        if(tags->hash[bin]!=hash)++tags->replace;
        slot->key=key;slot->mapping=mapping;
        std::copy_n(raw.data(),n,slot->sharps);
        slot->ib=prefix->index;slot->offset=prefix->packed_offset;slot->last=prefix->last;
        slot->ticket=pending;
        std::memcpy(slot->bindings.bytes,bind.bytes,size);
        tags->hash[bin]=hash;
        ++Crowd::stats.save;
    }
};
}
