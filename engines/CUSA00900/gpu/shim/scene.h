// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "crowd.h"
#include "pose405.h"
#include <cmath>
namespace Crowd {
inline thread_local bool mainPass=false;
// Sample the same 864-byte scene block as CameraMotion, only after copying it
// into a live, read-only constant ring slot. Never open guest pages for this.
inline void View(const unsigned char* p){
    if(!mainPass || (!Route() && !Map405::Enabled()))return;
    static thread_local U last=~U(0),attempt=~U(0);
    static thread_local unsigned tries=0;
    const U f=serial.load(std::memory_order_acquire);
    if(f/8==last)return;
    if(f/8!=attempt){attempt=f/8;tries=0;}
    if(tries>=5)return;
    ++tries;
    float d[6],v[12];
    std::memcpy(d,p,sizeof(d));
    if(!(d[0]>1.f && d[0]<50000.f) || !(d[4]>=64.f && d[5]>=64.f && std::abs(d[1]*d[0]-1.f)<1.e-3f))return;
    std::memcpy(v,p+180*sizeof(float),sizeof(v));
    for(auto a:v) if(!std::isfinite(a))return;
    last=f/8;
    Map405::px.store(v[3],std::memory_order_relaxed);
    Map405::py.store(v[7],std::memory_order_relaxed);
    Map405::pz.store(v[11],std::memory_order_relaxed);
    Map405::fx.store(v[2],std::memory_order_relaxed);
    Map405::fz.store(v[10],std::memory_order_relaxed);
    Map405::sample.store(unsigned(f),std::memory_order_release);
    if(!Route())return;
    auto u=std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    std::printf("XsView tick=%llu group=%llu pos=%.3f,%.3f,%.3f dir=%.4f,%.4f,%.4f size=%.0fx%.0f\n",
        (unsigned long long)u,(unsigned long long)last,v[3],v[7],v[11],v[2],v[6],v[10],d[4],d[5]);
}
}
