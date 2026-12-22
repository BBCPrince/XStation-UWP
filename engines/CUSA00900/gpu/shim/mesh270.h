#include <cstdint>
extern "C" unsigned xs_mesh_revisit(uintptr_t,uint64_t);
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "crowd.h"
namespace Crowd {
struct FillProfile {
    uint64_t protected_us=0,vs_time=0,is_time=0,vs_bytes=0,is_bytes=0,slow=0,leases=0,formed=0;
    uint64_t start=0;
    unsigned n=0,captures=0;
    struct Record{uintptr_t at; unsigned size,width;};
    Record samples[2048]{};
    void Add(uint64_t at,unsigned bytes,unsigned width,uint64_t watch,uint64_t elapsed){
        if(n<2048)samples[n]={uintptr_t(at),bytes,width};
        ++n;protected_us+=watch;
        if(width){is_time+=elapsed;is_bytes+=bytes;}
        else{vs_time+=elapsed;vs_bytes+=bytes;}
        if(watch+elapsed>slow)slow=watch+elapsed;
    }
    void Frame(unsigned spare){
        if(n && (n>=24 || is_time+vs_time+protected_us>=3000 || formed)){
            auto frame=serial.load(std::memory_order_acquire)-1;
            std::printf("XsMeshes group=%u frame=%u fills=%u vs=%llu indices=%llu vertexus=%u indexus=%u protect=%u peak=%u alloc=%u leases=%u spare=%u\n",
                frame/8,frame,n,(unsigned long long)vs_bytes,(unsigned long long)is_bytes,
                (unsigned)vs_time,(unsigned)is_time,(unsigned)protected_us,(unsigned)slow,
                (unsigned)formed,(unsigned)leases,spare);
            if(is_bytes+vs_bytes>=8*1024*1024){
                unsigned hits=0;
                for(unsigned i=0;i<n && i<2048;++i)
                    hits+=xs_mesh_revisit(samples[i].at,samples[i].size);
                std::printf("XsRevisit frame=%u refreshed=%u\n",frame,hits);
            }
            if(n>=75){
                char line[640];
                for(unsigned i=0;i<n && i<64;i+=16){
                    int used=std::snprintf(line,sizeof(line),"XsLayout frame=%u base=%u",frame,i);
                    for(unsigned j=i;j<n && j<i+16;++j)
                        used+=std::snprintf(line+used,sizeof(line)-used," %llx,%u,%u",(unsigned long long)samples[j].at,samples[j].size,samples[j].width);
                    std::puts(line);
                }
            }
        }
        n=0;leases=formed=slow=protected_us=vs_time=is_time=vs_bytes=is_bytes=0;
    }
};
}
