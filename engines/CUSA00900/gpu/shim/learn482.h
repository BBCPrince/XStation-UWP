// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
namespace Learn482 {
using U=std::uint64_t;
#ifdef LEARN482_TEST
inline std::atomic<bool> testOn{true};
#endif
inline bool enabled(){
#ifdef LEARN482_TEST
    return testOn.load(std::memory_order_relaxed);
#else
    static const bool allow=[](){
        bool value=true;
        if(auto* p=std::getenv("BB_GPU_USER_DIR");p && *p){
            const auto file=std::string(p)+"\\texture-balance.txt";
            if(auto* f=std::fopen(file.c_str(),"rb")){
                value=std::fgetc(f)!='0';std::fclose(f);
            }
        }
        std::printf("XsBalance482 active=%d maxRaw=192\n",int(value));
        return value;
    }();
    return allow;
#endif
}
inline std::atomic<U> frame{1};
inline std::atomic<U> swapped{},prepared{},missed{},blocked{};
struct Pattern {
    U current{},peakAt{},missAt{};
    unsigned consumed{},peak{};
    // Count only demand left after completed resource recycling. A frame
    // with no cold allocation still refreshes a previously learned target.
    void note(U tick,bool missing){
        if(current!=tick){
            if(tick<peakAt || tick-peakAt>720){peak=0;peakAt=0;}
            current=tick;consumed=0;
        }
        consumed=std::min(192u,consumed+1);
        if(missing){missAt=tick;++missed;}
        if(consumed>=peak){peak=consumed;peakAt=tick;}
    }
    unsigned target(U tick)const{
        if(!missAt || tick<missAt || tick-missAt>720 || tick<peakAt ||
            tick-peakAt>720 || peak<2)return 0;
        return peak;
    }
};
struct Choice{
    size_t pick{},donor{};
    unsigned need{},surplus{};
    bool stream{};
};
// The caller holds the stock lock. Never choose a donor based on its
// format alone. Keep a cushion for other recently consumed shapes.
template<class Shapes>
inline Choice choose(const Shapes& shapes,U tick){
    Choice out{};
    const bool enabled483=Ahead483::mode.load(std::memory_order_relaxed)==2;
    const auto f=Ahead483::serial.load(std::memory_order_relaxed);
    for(size_t i=0;i<shapes.size();++i){
        const auto& x=shapes[i];
        unsigned need=x.learn.target(tick);
        unsigned have=unsigned(x.blank.size()+x.ready.size());
        // First serve recent decoded textures with confirmed renderer keys.
        // Reserve their existing stock against competing refill decisions.
        const auto upcoming=enabled483?Ahead483::demand(x.streamKey,f):0u;
        if(upcoming>have && (!out.stream || upcoming-have>out.need)){
            out.need=upcoming-have;out.pick=i;out.stream=true;
        }else if(!out.stream && need>have && need-have>out.need){
            out.need=need-have;out.pick=i;
        }
        if(x.blank.empty())continue;
        unsigned keep=2;
        if(tick>=x.learn.current && tick-x.learn.current<=240)
            keep=std::max(keep,x.learn.peak);
        keep=std::max({keep,need,upcoming});
        if(have>keep && std::min(have-keep,unsigned(x.blank.size()))>out.surplus){
            out.surplus=std::min(have-keep,unsigned(x.blank.size()));out.donor=i;
        }
    }
    return out;
}
// First fill the reserved share. Leave the rest to the prior learned
// demand, using only unclaimed capacity for extra hints.
template<class Shapes>
inline Choice choose484(const Shapes& shapes,U tick,bool full){
    Choice out{};
    unsigned rank=0;
    for(size_t i=0;i<shapes.size();++i){
        const auto& x=shapes[i];
        const unsigned raw=unsigned(x.blank.size()),have=raw+unsigned(x.ready.size());
        const auto target=x.reserve484.target;
        const auto need=x.learn.target(tick);
        const auto goal=x.reserve484.goal;
        unsigned tag=0,deficit=0;
        if(target>raw){tag=3;deficit=target-raw;}
        else if(need>have){tag=2;deficit=need-have;}
        else if(!full&&goal>raw){tag=1;deficit=goal-raw;}
        if(tag>rank||(tag==rank&&deficit>out.need)){
            out.need=deficit;out.pick=i;out.stream=tag!=2;rank=tag;
        }
    }
    if(!full||!rank)return out;
    for(size_t i=0;i<shapes.size();++i){
        const auto& x=shapes[i];
        const auto raw=unsigned(x.blank.size()),ready=unsigned(x.ready.size());
        if(i==out.pick||raw<=x.reserve484.target)continue;
        unsigned keep=std::max(2u,x.learn.target(tick));
        if(tick>=x.learn.current&&tick-x.learn.current<=240)keep=std::max(keep,x.learn.peak);
        const auto floor=std::max(x.reserve484.target,keep>ready?keep-ready:0u);
        // A reservation may borrow a learned slot. Never replace another
        // protected one. Swap only one physical image per worker call.
        unsigned score=raw>floor?256u+raw-floor:rank==3?raw-x.reserve484.target:0;
        if(score>out.surplus){out.surplus=score;out.donor=i;}
    }
    return out;
}
}
