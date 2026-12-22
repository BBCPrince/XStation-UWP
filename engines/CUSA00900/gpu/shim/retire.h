// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "crowd.h"
#include <x86intrin.h>
namespace Crowd::Retire {
struct Sample {
    U clock=0,wall=0,host=0,signals=0;
    unsigned group=~0u,empty=0,queued=0,waiting=0,issued=0,num=0,stall=0,peak=0;
    void Begin(unsigned f){
        if((Mode()!='H' && Mode()!='O') || group==f/8)return;
        const auto t=__rdtsc();
        const auto us=std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
        if(clock && t>clock && num){
            double k=double(us-wall)/(t-clock);
            std::printf("XsRetire group=%u all=%u free=%u pending=%u copy=%u direct=%u host=%u signal=%u wait=%u backlog=%u\n",group,
                num,empty,waiting,queued,issued,(unsigned)(host*k),(unsigned)(signals*k),stall,peak);
        }
        *this={};clock=t;wall=us;group=f/8;
    }
};
inline thread_local Sample profile;
struct Timer {
    U t;U &dst;
    explicit Timer(U &v):t((Mode()=='H'||Mode()=='O')?__rdtsc():0),dst(v){}
    ~Timer(){if(t)dst+=__rdtsc()-t;}
};
}
