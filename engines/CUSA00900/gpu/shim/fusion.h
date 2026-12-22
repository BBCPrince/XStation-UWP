// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "crowd.h"
#include "video_core/renderer_vulkan/vk_draw_prep.h"
#include "shader_recompiler/specialization.h"
#include <bitset>
namespace Shader::Gcn {
const std::optional<FetchShaderData>& BorrowFetchShader(const Shader::Info&);
}
namespace Vulkan::Fusion {
inline auto& Recycled() {
    static thread_local std::optional<Shader::Gcn::FetchShaderData> value;
    return value;
}
using namespace Shader;
struct Sources {
    const Shader::Info* info=nullptr;
    AmdGpu::Buffer buf[Shader::NUM_BUFFERS];
    AmdGpu::Image img[Shader::NUM_IMAGES];
    AmdGpu::Sampler samp[Shader::NUM_SAMPLERS];
    unsigned Bytes() const noexcept{
        return info->buffers.size()*sizeof(buf[0])+info->images.size()*(sizeof(img[0])+sizeof(u64))
              +info->samplers.size()*sizeof(samp[0]);
    }
    void Copy(u8* p)const{
        const u32 nb=info->buffers.size(),ni=info->images.size(),ns=info->samplers.size();
        std::memcpy(p,buf,sizeof(*buf)*nb);p+=sizeof(*buf)*nb;
        std::memcpy(p,img,sizeof(*img)*ni);p+=sizeof(*img)*ni;
        std::memcpy(p,samp,sizeof(*samp)*ns);p+=sizeof(*samp)*ns;
        for(unsigned i=0;i<ni;++i){
            const u64 key=ImageDescHash(img[i],info->images[i]);
            std::memcpy(p+i*sizeof(u64),&key,sizeof(key));
        }
    }
};
struct Stats{
    unsigned attempts=0,hits=0,checks=0,bad=0,sent=0;
    uint64_t bytes=0;
    void Close(unsigned frame){
        if(!Crowd::Measuring() || frame%8)return;
        if(attempts||bad)std::printf("XsFusion group=%u attempts=%u fast=%u check=%u bad=%u sent=%u bytes=%llu\n",
            frame/8-1,attempts,hits,checks,bad,sent,(unsigned long long)bytes);
        *this={};
    }
};
inline thread_local Stats stats;
inline auto& Inputs() {
    static thread_local Sources slots[2]{};
    return slots;
}
inline thread_local bool capture=false;
inline int Which(const Info& info){
    return info.sw_stage==SwStage::Vertex?0:info.sw_stage==SwStage::Fragment?1:-1;
}
struct Prepare{
    bool active;
    explicit Prepare(bool enabled){
        unsigned g=Crowd::serial.load(std::memory_order_acquire)/8;
        const bool test=(g&3)==1||(g&3)==2;
        active=enabled && (Crowd::Mode()=='O'||((Crowd::Mode()=='U'||Crowd::Mode()=='A') && test));
        if(active){
            Inputs()[0].info=Inputs()[1].info=nullptr;
            capture=true;
        }
    }
    ~Prepare(){if(active)capture=false;}
};
inline const Sources* Source(const Info& info){
    if(!capture)return nullptr;
    const auto i=Which(info);
    return i>=0 && Inputs()[i].info==&info?&Inputs()[i]:nullptr;
}

// Compare the same fields as StageSpecialization while collecting the descriptors
// which the original specialization constructor would otherwise throw away.
// Only VS/PS. Other stages still take the full compiler path.
inline bool Match(const StageSpecialization& want,const Info& info,const RuntimeInfo& rt,
                  const Profile& profile_,Backend::Bindings initial,Sources& target){
    if(!want.Valid() || want.runtime_info!=rt || want.start!=initial ||
       want.buffers.size()!=info.buffers.size() || want.images.size()!=info.images.size() ||
       want.samplers.size()!=info.samplers.size() || !want.fmasks.empty() || !info.fmasks.empty() ||
       info.images.size()+info.buffers.size()>StageSpecialization::MaxStageResources)return false;
    const auto& fetch=Gcn::BorrowFetchShader(info);
    if(want.fetch_shader_data!=fetch)return false;
    if(info.sw_stage==SwStage::Vertex && fetch){
        if(want.vs_attribs.size()!=fetch->attributes.size())return false;
        unsigned i=0;
        for(const auto& desc:fetch->attributes){
            const auto sharp=desc.GetSharp(info);
            VsAttribSpecialization spec{};
            if(sharp){
                using Kind=Gcn::VertexAttribute::InstanceIdType;
                const auto rate=desc.GetStepRate();
                if(rate!=Kind::None)
                    spec.divisor=rate==Kind::OverStepRate0?rt.sw.vs.step_rate_0:
                                 rate==Kind::OverStepRate1?rt.sw.vs.step_rate_1:1;
                spec.num_class=AmdGpu::GetNumberClass(sharp.GetNumberFmt());
                spec.dst_select=sharp.DstSelect();
            }
            if(spec!=want.vs_attribs[i++])return false;
        }
    }else if(!want.vs_attribs.empty())return false;
    struct Snapshot {
        const Info& info;
        std::span<const u32> data;
        std::span<const u32> FlatUserData()const noexcept{return data;}
        VAddr ProgramBase()const noexcept{return info.ProgramBase();}
    } source{info,info.FlatUserData()};
    std::bitset<StageSpecialization::MaxStageResources> bits;
    unsigned i=0,j=0;
    for(const auto& desc:info.buffers){
        const auto sharp=desc.GetSharp(source);
        target.buf[i]=sharp;
        if(sharp){
            bits.set(j);
            BufferSpecialization spec{};
            spec.null_resource=sharp.base_address==0 || sharp.GetSize()==0;
            spec.stride=sharp.GetStride();
            spec.is_formatted=desc.is_formatted;
            spec.swizzle_enable=sharp.swizzle_enable;
            if(spec.is_formatted){
                spec.data_format=static_cast<u32>(sharp.GetDataFmt());
                spec.num_format=static_cast<u32>(sharp.GetNumberFmt());
                spec.dst_select=sharp.DstSelect();
                spec.num_conversion=sharp.GetNumberConversion();
            }
            if(spec.swizzle_enable){
                spec.index_stride=sharp.index_stride;spec.element_size=sharp.element_size;
            }
            if(spec!=want.buffers[i])return false;
        }
        ++i;++j;
    }
    i=0;
    for(const auto& desc:info.images){
        const auto sharp=desc.GetSharp(source);
        target.img[i]=sharp;
        if(sharp){
            bits.set(j);
            ImageSpecialization spec{};
            spec.type=sharp.GetViewType(desc.is_array);
            spec.is_integer=AmdGpu::IsInteger(sharp.GetNumberFmt());
            spec.is_storage=desc.is_written;
            spec.is_cube=sharp.IsCube();
            if(spec.is_storage){
                spec.dst_select=sharp.DstSelect();
                if(profile_.needs_typed_storage_images || desc.is_atomic){
                    spec.storage_data_format=sharp.GetDataFmt();
                    spec.storage_num_format=sharp.GetNumberFmt();
                }
            }else spec.is_srgb=sharp.GetNumberFmt()==AmdGpu::NumberFormat::Srgb;
            spec.num_conversion=sharp.GetNumberConversion();
            spec.num_bindings=desc.mip_fallback_mode==MipStorageFallbackMode::DynamicIndex?
                              (sharp.last_level-sharp.base_level+1):1;
            if(spec!=want.images[i])return false;
        }
        ++i;++j;
    }
    if(bits!=want.bitset)return false;
    i=0;
    for(const auto& desc:info.samplers){
        const auto sharp=desc.GetSharp(source);
        target.samp[i]=sharp;
        SamplerSpecialization spec{};
        if(sharp){
            spec.force_unnormalized=sharp.force_unnormalized;
            spec.force_degamma=sharp.force_degamma;
        }
        if(spec!=want.samplers[i++])return false;
    }
    return true;
}

inline bool MatchCurrent(const StageSpecialization& want,const Info& info,const RuntimeInfo& rt,
                         const Profile& profile,Backend::Bindings initial){
    int idx=Which(info);
    if(!capture || idx<0)return false;
    auto& x=Inputs()[idx];
    x.info=nullptr;
    ++stats.attempts;
    if(!Match(want,info,rt,profile,initial,x))return false;
    if(Crowd::Measuring() && ((stats.hits+stats.bad)&127u)==0){
        ++stats.checks;
        auto old=StageSpecialization(info,rt,profile,initial);
        if(!(want==old)){++stats.bad;return false;}
    }
    ++stats.hits;
    x.info=&info;
    return true;
}
struct Received{
    const Info* info=nullptr;
    PreparedStage stage{};
    void Set(const Info& s,const u8* p){
        info=&s;
        stage.num_buffers=s.buffers.size();
        stage.num_images=s.images.size();
        stage.num_samplers=s.samplers.size();
        stage.buffer_sharps=reinterpret_cast<const AmdGpu::Buffer*>(p);
        p+=stage.num_buffers*sizeof(*stage.buffer_sharps);
        stage.image_sharps=reinterpret_cast<const AmdGpu::Image*>(p);
        p+=stage.num_images*sizeof(*stage.image_sharps);
        stage.sampler_sharps=reinterpret_cast<const AmdGpu::Sampler*>(p);
        p+=stage.num_samplers*sizeof(*stage.sampler_sharps);
        stage.image_hashes=reinterpret_cast<const u64*>(p);
    }
    bool Equal()const{
        for(u32 i=0;i<stage.num_buffers;i++){
            auto ref=info->buffers[i].GetSharp(*info);
            if(std::memcmp(stage.buffer_sharps+i,&ref,sizeof(ref)))return false;
        }
        for(u32 i=0;i<stage.num_images;i++){
            auto ref=info->images[i].GetSharp(*info);
            if(std::memcmp(stage.image_sharps+i,&ref,sizeof(ref))
               || stage.image_hashes[i]!=ImageDescHash(ref,info->images[i]))return false;
        }
        for(u32 i=0;i<stage.num_samplers;i++){
            auto ref=info->samplers[i].GetSharp(*info);
            if(std::memcmp(stage.sampler_sharps+i,&ref,sizeof(ref)))return false;
        }
        return true;
    }
};
inline thread_local Received output[2];
inline void Clear(){output[0].info=output[1].info=nullptr;}
inline const PreparedStage* Accept(const Shader::Info& info){
    const int i=Which(info);
    if(i<0 || output[i].info!=&info)return nullptr;
    static thread_local unsigned turn=0;
    if(Crowd::Measuring() && (++turn&63u)==0){
        ++Crowd::stats.validate;
        if(!output[i].Equal()){++Crowd::stats.bad;return nullptr;}
    }
    return &output[i].stage;
}
} // namespace Vulkan::Fusion
