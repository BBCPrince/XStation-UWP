// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <string>
#include "common/thread.h"
#include "pace430.h"

// Only the presentation thread waits for the display clock. The guest still
// produces one genuine image per completed flip, using the existing bounded
// free_queue. A slot is only returned after the final blit is submitted and
// the producer still waits for its timeline before reuse.
namespace Flow443 {
struct Config {
    int slots = 0;
    int hz1000 = 0;
    bool active = false;
};
inline Config Parse(int slots,int h,bool supported) {
    if (!supported || slots < 0 || slots > 4 || (h && (h < 59000 || h > 60000))) return {};
    return {slots,h,true};
}
inline const Config& Read() {
    static const Config cfg=[] {
        const char* dir=std::getenv("BB_GPU_USER_DIR");
        if(!dir || !Queue429::Two())return Config{};
        auto f=std::fopen((std::string(dir)+"\\xs-flow443.txt").c_str(),"rb");
        if(!f)return Queue429::Native60() && Queue429::Mode()=='2'
            ? Parse(4,59940,true) : Config{};
        int slots=-1,h=-1;
        int ok=std::fscanf(f,"%d %d",&slots,&h);
        std::fclose(f);
        return Parse(slots,h,ok==2);
    }();
    return cfg;
}
using Clock=std::chrono::steady_clock;
using Ns=std::chrono::nanoseconds;
struct ClockState {
    Clock::time_point target{};
    Clock::time_point Next(Clock::time_point now,int rate) {
        if(!rate){target={};return now;}
        const auto step=Ns((1000000000000LL+rate/2)/rate);
        // Reset after a pause or a missed slot. Pay back small wake-up
        // errors on the next frame, never compress a run into a burst.
        if(target==Clock::time_point{} || now>target+step/4 || target>now+step)
            target=now;
        auto due=target;
        target+=step;
        return due;
    }
};
inline void OnPresent(bool regular) {
    static thread_local ClockState state;
    auto& cfg=Read();
    if(!cfg.active)return;
    if(!regular){state={};return;}
    Pace430::Wait();
    const auto now=Clock::now();
    const auto due=state.Next(now,cfg.hz1000);
    if(due>now) Common::PreciseSleepUntil(due);
}
} // namespace Flow443
