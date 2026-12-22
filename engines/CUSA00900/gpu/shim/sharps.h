// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "crowd.h"
namespace Crowd {
inline bool Sequential(){return Mode()!='W' && Test(128);}
inline bool SequentialA(){
    const auto mode=Mode();
    if(mode=='L')return true;
    if(mode!='J')return false;
    const auto group=serial.load(std::memory_order_acquire)/8;
    return (group&3)==1 || (group&3)==2;
}
// Resource table is an immutable snapshot for *this packet* only. A later
// packet can reuse the shader, never the pointer to its user data.
struct Sharps {
    const Shader::Info& stage;
    std::span<const u32> flat;
    bool fast;
    explicit Sharps(const Shader::Info& s,bool on):stage(s),flat(on?s.FlatUserData():std::span<const u32>{}),fast(on) {}
    std::span<const u32> FlatUserData()const noexcept{return flat;}
    VAddr ProgramBase()const noexcept{return stage.ProgramBase();}
    template<class T> bool Linear(const Shader::SharpFetch<T>& f,T& result)const noexcept{
        static_assert(sizeof(Shader::SharpLocation)==2);
        constexpr unsigned n=sizeof(T)/4;
        static_assert(n==4||n==8);
        if(f.load_mask!=((1u<<n)-1))return false;
        const unsigned a=f.offsets[0];
        if(a+n>flat.size() || a+n>Shader::UNKNOWN_LOCATION)return false;
        uint64_t h;
        std::memcpy(&h,f.offsets.data(),8);
        constexpr uint64_t splat=0x0001000100010001ull;
        if(h!=a*splat+0x0003000200010000ull)return false;
        if constexpr(n==8){
            std::memcpy(&h,f.offsets.data()+4,8);
            if(h!=a*splat+0x0007000600050004ull)return false;
        }
        std::memcpy(&result,flat.data()+a,sizeof(T));
        return true;
    }
    template<class Desc> auto Read(const Desc& desc)const noexcept{
        if(!fast)return desc.GetSharp(stage);
        using T=decltype(desc.GetSharp(stage));
        T data;
        if(desc.post_op!=Shader::SharpFetchPostOp::None)return desc.GetSharp(*this);
        if constexpr(std::is_same_v<T,AmdGpu::Image>){
            if(desc.is_depth || desc.is_r128)return desc.GetSharp(*this);
        }
        if(!Linear(desc.sharp_fetch,data))return desc.GetSharp(*this);
        if constexpr(!std::is_same_v<T,AmdGpu::Sampler>){
            if(!data.Valid())return desc.GetSharp(*this);
        }
        if(Measuring()){
            static thread_local unsigned samples=0;
            if((++samples&255u)==0){
                auto ref=desc.GetSharp(stage);
                ++stats.validate;
                if(std::memcmp(&data,&ref,sizeof data)){++stats.bad;return ref;}
            }
        }
        return data;
    }
};
}
