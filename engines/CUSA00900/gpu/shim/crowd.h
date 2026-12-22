// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <string>

namespace Crowd {
using U=std::uint64_t;
enum : unsigned { Mesh=1, Descriptors=2, Images=4, Constants=8, Dense=16, Parallel=32, Backing=64, All=127 };

// Read once. Use the quiet optimized path for a regular game launch.
inline int RawMode() {
    static int value=[] {
        auto* base=std::getenv("BB_GPU_USER_DIR");
        if(!base) return 0;
        auto* file=std::fopen((std::string(base)+"\\gpu-draw.txt").c_str(),"rb");
        if(!file)return int('q');
        int code=std::fgetc(file);
        std::fclose(file);
        return code;
    }();
    return value;
}
inline int Mode(){const auto m=RawMode();return m=='o'||m=='q'||m=='t'?'O':m;}
inline bool Measuring(){return RawMode()>='A' && RawMode()<='Z';}
inline bool Tracking(){return RawMode()=='o'||Measuring();}
inline bool Route(){return RawMode()=='t'||Tracking();}
inline bool Deferred(){return Mode()=='O'||Mode()=='E'||Mode()=='A'||Mode()=='S'||Mode()=='G'||Mode()=='R'||Mode()=='I'||Mode()=='H'||Mode()=='B'||Mode()=='U'||Mode()=='L'||Mode()=='J'||Mode()=='W'||Mode()=='K'||Mode()=='Q'||Mode()=='V'||Mode()=='P'||Mode()=='D'||Mode()=='F'||Mode()=='Y'||Mode()=='f';}
inline std::atomic<unsigned> serial{0};
struct Data {
    unsigned flags=0,group=~0u,start=0;
    U time=0;
    unsigned all=0,hit=0,save=0,stale=0,validate=0,bad=0,eligible=0,used=0,tex=0,mt=0,descs=0;
    unsigned extra[12]{};
    void advance(unsigned f) {
        const unsigned g=f/8;
        if(g==group)return;
        const int mode=Mode();
        if(Tracking()){
            U now=std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            if(time)std::printf("XsCrowd tick=%llu group=%u flags=%u frames=%u us=%llu draws=%u eligible=%u reuse=%u retained=%u invalid=%u check=%u mismatch=%u saved=%u tex=%u mat=%u sets=%u a=%u b=%u c=%u d=%u e=%u f=%u g=%u h=%u i=%u j=%u k=%u l=%u\n",
                (unsigned long long)(now/1000), group,flags,f-start,(unsigned long long)(now-time),all,eligible,hit,save,stale,validate,bad,used,tex,mt,descs,extra[0],extra[1],extra[2],extra[3],extra[4],extra[5],extra[6],extra[7],extra[8],extra[9],extra[10],extra[11]);
            *this={};time=now;start=f;
        }else{ *this={};start=f; }
        group=g;
        const bool trial=(g&3)==1 || (g&3)==2;
        switch(mode) {
        case 'O': flags=438583679|(trial?0:0);break;
        case 'E': flags=All|(trial?4096:0);break;
        case 'A': flags=All|(trial?256:0);break;
        case 'S': flags=All;break;
        case 'G': flags=All;break;
        case 'R': flags=All|(trial?2048:0);break;
        case 'I': flags=All;break;
        case 'H': flags=All|(trial?1024:0);break;
        case 'B': flags=All|(trial?512:0);break;
        case 'U': flags=All|(trial?256:0);break;
        case 'L': flags=All|128;break;
        case 'J': flags=All|(trial?128:0);break;
        case 'W': flags=All|(trial?128:0);break;
        case 'K': flags=trial?All:(All&~Backing);break;
        case 'M': flags=Mesh;break;
        case 'X': flags=trial?Mesh:0;break;
        case 'Q': flags=Descriptors|Dense|(trial?Constants|Parallel:0);break;
        case 'V': flags=(All&~(Constants|Parallel))|(trial?Constants|Parallel:0);break;
        case 'N': flags=trial?Dense:0;break;
        case 'P': flags=Descriptors|(trial?Dense:0);break;
        case 'T': flags=trial?Images:0;break;
        case 'Y': flags=Descriptors|(trial?(Mesh|Images|Constants|Dense|Parallel|Backing):0);break;
        case 'D': flags=Descriptors;break;
        case 'F': case 'f': flags=All;break;
        case 'Z': flags=trial?(All&~Descriptors):0;break;
        default: flags=0;break;
        }
    }
};
inline thread_local Data stats;
inline thread_local bool disabled=false;
inline bool Batch(unsigned f){
    const int mode=Mode();
    const auto g=f/8;
    if (mode=='Y' || mode=='Z' || mode=='Q' || mode=='V') return (g&3)==1 || (g&3)==2;
    return mode=='O'||mode=='E'||mode=='A'||mode=='S'||mode=='G'||mode=='R'||mode=='I'||mode=='H'||mode=='B'||mode=='U'||mode=='L'||mode=='J'||mode=='W'||mode=='K'||mode=='F'||mode=='f'||mode=='C';
}
inline void OnDraw(){
    if(Mode())stats.advance(serial.load(std::memory_order_acquire));
}
inline bool Test(unsigned bit) {return (stats.flags&bit)!=0;}
struct Stamp {
    void* slab;
    const void* owner;
    U tag;
    U address;
    std::uint32_t bytes;
};
struct Ticket {
    static constexpr unsigned MaxRanges=5;
    Stamp parts[MaxRanges]{};
    U version, retirement;
    unsigned count=0;
    void Add(void* slab,const void* owner,U tag,U at,std::uint32_t bytes,U epoch,U life) {
        if(count>=MaxRanges || (count && (version!=epoch || retirement!=life))){
            count=MaxRanges+1;return;
        }
        version=epoch;retirement=life;
        parts[count++]={slab,owner,tag,at,bytes};
    }
};
inline thread_local Ticket* recording=nullptr;
inline void Remember(void* slab,const void* owner,U tag,U address,std::uint32_t size,U epoch,U life){
    if(recording)recording->Add(slab,owner,tag,address,size,epoch,life);
}
}
extern "C" uint64_t xs_map_generation(void);
