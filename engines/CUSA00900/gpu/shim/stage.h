// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "crowd.h"
#include "ring.h"
#include "bbport_process_memory.h"
#include <x86intrin.h>
namespace Crowd {
struct alignas(128) Sum { std::atomic<U> cycles{0}; };
inline Sum vk,flush,host;
struct Scoped {
    Sum* sum;
    U start;
    explicit Scoped(Sum& s):sum(Measuring()?&s:nullptr),start(sum?__rdtsc():0){}
    ~Scoped(){if(sum)sum->cycles.fetch_add(__rdtsc()-start,std::memory_order_relaxed);}
};
struct alignas(128) Stage {
    U start=0, last=0,begin=0,drain=0,busy=0,ring=0,sampled=0,idle=0,calls=0,cnt=0,serial=0;
    U previous[3]{};
    U passed[262]{},freq[262]{},ready=0,state=0,post=0,cycles=0,ngfx=0;
    struct Scope {
        Stage& s; U t=0;
        explicit Scope(Stage& m):s(m){
            if(Measuring() && ((++s.ngfx*0x9e3779b9u)&31u)==3){t=__rdtsc(); ++s.cycles;}
        }
        void Picked(){if(t){const U end=__rdtsc(); s.state+=end-t;t=end;}}
        void Publish(){if(t){const U end=__rdtsc(); s.post+=end-t;t=end;}}
        ~Scope(){if(t)s.ready+=__rdtsc()-t;}
    };
    void Before() {if(!(calls++&15) && Measuring()) {++sampled;begin=__rdtsc();}}
    template<class Pipe> void After(Pipe& pipe) {
        if(begin){ring+=__rdtsc()-begin;begin=0;idle+=pipe.Idle();}
    }
    template<class Pipe> void Submit(Pipe& pipe,unsigned frame) {
        if(!Route() || frame%8)return;
        const auto t=__rdtsc();
        const U us=std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        const U v[]={vk.cycles.load(std::memory_order_relaxed),flush.cycles.load(std::memory_order_relaxed),
                     host.cycles.load(std::memory_order_relaxed)};
        const U work=pipe.busy_cycles.load(std::memory_order_relaxed);
        if(start && t>start){
            const double scale=double(us-last)/(t-start);
            auto micros=[&](U c){return (unsigned long long)(c*scale);};
            std::printf("XsStages tick=%llu group=%u us=%llu draws=%llu drain=%llu draw=%llu vk=%llu sync=%llu host=%llu gather=%llu idle=%llu sample=%llu ring=%llu direct=%llu\n",
                (unsigned long long)BbProcessMemory::TickMilliseconds(),(frame-1)/8,
                (unsigned long long)(us-last),(unsigned long long)calls,
                micros(pipe.drain_cycles-drain),micros(work-busy),micros(v[0]-previous[0]),
                micros(v[1]-previous[1]),micros(v[2]-previous[2]),micros(ring*calls/(sampled?sampled:1)),
                (unsigned long long)idle,(unsigned long long)sampled,Vulkan::CommandRing().reads,Vulkan::CommandRing().hits);
            Vulkan::CommandRing().reads=Vulkan::CommandRing().hits=0;
            if(Tracking()){
            U part[8]{},big=0,hits=0;
            unsigned cause=0;
            static_assert(Pipe::NumReasons==262);
            for(unsigned i=0;i<Pipe::NumReasons;i++){
                const U x=pipe.cycles_by_reason[i];
                const U time=x>=passed[i]?x-passed[i]:x;
                passed[i]=x;part[i<256?0:i-255]+=time;
                if(big<time){big=time;cause=i;}
                const U n=pipe.drains_by_reason[i];
                hits+=n>=freq[i]?n-freq[i]:n;freq[i]=n;
            }
            const U samples=cycles?cycles:1;
            std::printf("XsCommand group=%u select=%llu pack=%llu end=%llu calls=%llu packet=%llu ram=%llu cmds=%llu async=%llu submit=%llu draws=%llu raster=%llu cause=%u spent=%llu\n",
                (frame-1)/8,micros(state*ngfx/samples),micros(post*ngfx/samples),micros(ready*ngfx/samples),
                (unsigned long long)hits,micros(part[0]),micros(part[1]),micros(part[2]),micros(part[3]),micros(part[4]),
                micros(part[5]),micros(part[6]),cause,micros(big));
        }
        }
        for(unsigned i=0;i<3;i++)previous[i]=v[i];
        start=t;last=us;busy=work;drain=pipe.drain_cycles;
        ring=calls=sampled=idle=0;
        ready=state=post=cycles=ngfx=0;
    }
};
inline thread_local Stage stage;
}
