// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "crowd.h"
#include <x86intrin.h>
namespace Crowd::Activity {
struct Engine {
    struct Prior {
        U addr;
        unsigned char saved[512];
    };
    Prior aliases[32]{};
    U start=0,old=0,count=0,first=0,identical=0,ticks=0,same=0,mem=0,max=0;
    unsigned n=0;
    void Check(U p,unsigned len,unsigned offset,const void* src,U wait,U elapsed){
        ticks+=wait;mem+=elapsed;
        if(max<wait)max=wait;
        if(len!=512 || offset!=17672)return;
        ++count;
        for(auto& a:aliases){
            if(a.addr==p){
                if(!std::memcmp(a.saved,src,512)){++identical;same+=wait;}
                else std::memcpy(a.saved,src,512);
                return;
            }
        }
        ++first;
        auto& a=aliases[n++&31];a.addr=p;
        std::memcpy(a.saved,src,512);
    }
    void Report(unsigned frame){
        if(!Measuring()||(frame&7))return;
        const U t=__rdtsc();
        const U us=std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
        if(start && t>start && count){
            double k=double(us-old)/(t-start);
            std::printf("XsConstants group=%u watched=%u repeat=%u new=%u stalled=%llu same=%llu mem=%llu max=%llu\n",frame/8-1,
             (unsigned)count,(unsigned)identical,(unsigned)first,(unsigned long long)(ticks*k),
             (unsigned long long)(same*k),(unsigned long long)(mem*k),(unsigned long long)(max*k));
        }
        start=t;old=us;count=first=identical=ticks=same=mem=max=0;
    }
};
inline thread_local Engine ce;
enum Kind{Write,Depth,Dma,Eos,Eop,Signal,Count};
struct Events {
    U sum[Count]{},calls[Count]{},high[Count]{},start=0,old=0;
    unsigned group=~0u;
    void Begin(unsigned frame){
        if(group==frame/8||!Measuring())return;
        const U t=__rdtsc();
        const U us=std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
        if(start&&t>start){
            const double k=double(us-old)/(t-start);
            char line[512];
            auto n=std::snprintf(line,sizeof(line),"XsTasks group=%u",group);
            for(unsigned i=0;i<Count;i++)if(calls[i])
                n+=std::snprintf(line+n,sizeof(line)-n," c%u=%u t%u=%u m%u=%u",i,(unsigned)calls[i],i,(unsigned)(sum[i]*k),i,(unsigned)(high[i]*k));
            std::puts(line);
        }
        *this={};start=t;old=us;group=frame/8;
    }
};
inline thread_local Events events;
struct Scope {
    U start;
    Kind k;
    explicit Scope(Kind id):start(Measuring()?__rdtsc():0),k(id){}
    ~Scope(){
        if(start){
            auto dt=__rdtsc()-start;
            events.sum[k]+=dt; ++events.calls[k];
            if(events.high[k]<dt)events.high[k]=dt;
        }
    }
};
}
