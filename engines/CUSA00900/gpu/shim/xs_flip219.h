#pragma once
#include <cstdio>
#include <cstdint>
#include <chrono>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <string>
#include "bbport_process_memory.h"
namespace XsFlip {
using us=long long;
inline us now() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
struct Stamp {
    us begin{},queued{},flip{},call{},acquire{},flush{},done{};
    unsigned long long ready{};
    bool game{}, ok{};
    int mode{},rate{};
};
inline Stamp stamps[256];
inline thread_local Stamp current;
inline thread_local int mode=0;
inline thread_local unsigned redrawn=0,blank=0;
inline int check() {
    static thread_local us poll{};
    const auto t=now();
    if(t>=poll){
        poll=t+1000000;
        const auto* root=std::getenv("BB_GPU_USER_DIR");
        const char* native60=std::getenv("BB_XS_NATIVE_60");
        int value=native60 && native60[0]=='1' && native60[1]==0;
        if(root) {
            const auto path=std::string(root)+"\\flip-wake.txt";
            if(auto* f=std::fopen(path.c_str(),"rb")){
                value=std::fgetc(f)=='1';
                std::fclose(f);
            }
        }
        mode=value;
    }
    return mode;
}
inline void record() {
    const auto& f=current;
    static thread_local Stamp prev{};
    struct Counters {
        us start{},q{},qmax{},sw{},ac{},fl{},pr{},prep{},source{},source_max{};
        unsigned frames{},fresh{},fail{},duplicate{},late{},hitch{},details{};
        us intervals[256]{};
    };
    static thread_local Counters c{};
    if(!f.game || !prev.done || prev.mode!=f.mode || !prev.game) {
        c={};c.start=f.done;prev=f;redrawn=blank=0;return;
    }
    auto delta=f.done-prev.done, origin=f.queued-prev.queued;
    auto q=f.flip-f.queued, sw=f.call-f.flip;
    c.q+=q;c.qmax=std::max(c.qmax,q);c.sw+=sw;
    c.source+=origin;c.source_max=std::max(c.source_max,origin);
    c.prep+=f.queued-f.begin;
    if(f.ok) {
        c.ac+=f.acquire-f.call;c.fl+=f.flush-f.acquire;c.pr+=f.done-f.flush;
        if(f.ready>prev.ready) ++c.fresh;else ++c.duplicate;
    } else ++c.fail;
    if(delta>18000)++c.late;
    if(delta>22000)++c.hitch;
    if(delta>22000 && c.details++<5)
        std::printf("XsLate tick=%llu mode=%d dt=%lld source=%lld prep=%lld q=%lld prevq=%lld sw=%lld ac=%lld flush=%lld present=%lld ok=%d\n",
           (unsigned long long)BbProcessMemory::TickMilliseconds(),f.mode,delta,origin,f.queued-f.begin,q,
           prev.flip-prev.queued,sw,f.acquire-f.call,f.flush-f.acquire,f.done-f.flush,int(f.ok));
    c.intervals[c.frames++]=delta;
    if(f.done-c.start>=2000000 || c.frames>=256){
        const unsigned n=c.frames;
        std::sort(c.intervals,c.intervals+n);
        std::printf("XsFlip tick=%llu mode=%d rate=%d n=%u fresh=%u duplicate=%u failed=%u reused=%u blank=%u us=%lld q=%lld qmax=%lld sw=%lld prep=%lld ac=%lld flush=%lld present=%lld source_max=%lld p50=%lld p95=%lld p99=%lld max=%lld late=%u hitch=%u\n",
           (unsigned long long)BbProcessMemory::TickMilliseconds(),f.mode,f.rate,n,c.fresh,
           c.duplicate,c.fail,redrawn,blank,f.done-c.start,c.q/n,c.qmax,c.sw/n,c.prep/n,c.ac/n,c.fl/n,c.pr/n,
           c.source_max,c.intervals[n/2],c.intervals[n*95/100],c.intervals[n*99/100],c.intervals[n-1],c.late,c.hitch);
        c={};c.start=f.done;redrawn=blank=0;
    }
    prev=f;
}
}
