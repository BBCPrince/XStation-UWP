// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "crowd.h"
namespace XsSource {
inline thread_local bool active;
struct Scope {
    bool previous;
    explicit Scope(bool enabled):previous(active){active=enabled;}
    ~Scope(){active=previous;}
    Scope(const Scope&)=delete;
};
struct Budget {
    unsigned frame=~0u,used=0,requests=0,staged=0,volume=0;
    uint64_t seen[512]{};
    bool Admit(unsigned f,uint64_t address,unsigned size) {
        if(frame!=f) {
            if(f/8!=frame/8 && Crowd::Measuring() && frame!=~0u){
                std::printf("XsSources group=%u eligible=%u sent=%u kib=%u\n",
                            frame/8,requests,staged,volume>>10);
                requests=staged=volume=0;
            }
            std::memset(seen,0,sizeof(seen));frame=f;used=0;
        }
        ++requests;
        if(size>4u*1024*1024-used)return false;
        auto& slot=seen[(address*0x9e3779b97f4a7c15ull)>>55];
        if(slot==address)return false;
        slot=address;
        return true;
    }
    void Sent(unsigned size) {++staged;used+=size;volume+=size;}
};
inline thread_local Budget budget;
}
