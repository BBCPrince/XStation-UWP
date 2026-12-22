// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "pressure473.h"
#include <array>
#include <cstdint>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace XsUpload471 {
using U=std::uint64_t;
constexpr U MiB=1024*1024, block=16*MiB, soft=2*block, cap=3*block;
constexpr U pressure=512*MiB, streamReserve=384*MiB, emergency=256*MiB;
struct Candidate {
    U tick=0;
    unsigned kind=0;
    unsigned index=0;
    constexpr void consider(U last,U current,unsigned type,unsigned slot) {
        // A tick being recorded cannot be waited on from the allocator.
        if(last && last<current && (!tick || last<tick)) {
            tick=last; kind=type; index=slot;
        }
    }
};
enum class Action { normal, submit, overlap, retire };
constexpr Action plan(U limit,U allocated,bool ringsOnly,bool valid,U room,U earlier,bool adaptive) {
    if(!ringsOnly || !valid || limit!=soft || allocated!=cap ||
       room>=pressure || room<emergency) return Action::normal;
    // Space here is already charged. Don't spend the streaming reserve on a
    // new allocation. Under tighter pressure free an old block immediately.
    if(room<(adaptive?XsPressure473::overlapFloor:streamReserve+block)) return earlier ? Action::retire : Action::normal;
    return earlier ? Action::overlap : Action::submit;
}
inline bool enabled() {
    static const bool on=[]{
        const char* dir=std::getenv("BB_GPU_USER_DIR");
        int mode=1;
        if(dir && *dir) {
            const auto path=std::string(dir)+"\\upload-overlap.txt";
            if(auto* f=std::fopen(path.c_str(),"rb")) {
                if(std::fgetc(f)=='0')mode=0;
                std::fclose(f);
            }
        }
        std::printf("XsUpload471 active=%d softMiB=32 maxRingMiB=48\n",mode);
        return mode!=0;
    }();
    return on;
}
struct Stats {
    U burst{},sent{},overlap{},retired{},reused{},waits{},waitUs{},maxUs{},fallback{},last{};
    void report(U now) {
        if(now-last<2000)return;
        if(burst||sent||overlap||retired||reused||waits||fallback)
            std::printf("XsUpload473 tick=%llu burst=%llu sent=%llu overlapping=%llu trimmed=%llu reused=%llu waits=%llu wait_us=%llu max_wait_us=%llu full=%llu\n",
                (unsigned long long)now,(unsigned long long)burst,(unsigned long long)sent,(unsigned long long)overlap,
                (unsigned long long)retired,(unsigned long long)reused,(unsigned long long)waits,
                (unsigned long long)waitUs,(unsigned long long)maxUs,(unsigned long long)fallback);
        *this={};last=now;
    }
};
inline thread_local Stats stats;
template<typename Scheduler>
inline bool retire(Scheduler& s, U tick) {
    if(!tick || tick>=s.CurrentTick())return false;
    if(!s.IsFree(tick)){
        const auto start=std::chrono::steady_clock::now();
        s.Wait(tick);
        const U us=std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now()-start).count();
        ++stats.waits;stats.waitUs+=us;
        if(stats.maxUs<us)stats.maxUs=us;
    }
    return s.IsFree(tick);
}
} // namespace XsUpload471
