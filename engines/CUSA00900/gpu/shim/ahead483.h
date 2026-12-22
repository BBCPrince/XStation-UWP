// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include "reserve484.h"
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

// Only numeric shape requests reach the worker. Never hold decompressor
// pointers, touch guest pages later or use a prediction to select image data.
namespace Ahead483 {
using U=std::uint64_t;
using B=std::uint8_t;
using A=std::atomic<U>;
static_assert(A::is_always_lock_free);
inline std::atomic<unsigned> mode{0};
inline A serial{1},headers{},accepted{},split{},stamps{},collisions{},forecasts{},consumed{},
         trades{},withHint{},dropped{},eligible{},samples{},observed{},preloaded{},stocked{};
inline A ages[5]{},frameAges[5]{};
inline constexpr unsigned life=120, maxImages=192;
inline void init(){
    unsigned setting=3;
    if(auto* root=std::getenv("BB_GPU_USER_DIR");root&&*root){
        if(auto* f=std::fopen((std::string(root)+"\\texture-ahead.txt").c_str(),"rb")){
            int c=std::fgetc(f);std::fclose(f);
            setting=c>='0' && c<='3'?unsigned(c-'0'):0;
        }
    }
    mode.store(setting,std::memory_order_release);
    std::printf("XsAhead483 mode=%u liveFrames=%u maxRaw=192 capMiB=16\n",setting,setting==3?Reserve484::lifetime:life);
    std::printf("XsReserve484 active=%u maxKiB=6144 maxFrames=1800 softMiB=352 drainMiB=320\n",unsigned(setting==3));
}
inline unsigned format(unsigned x){
    switch(x){
    case 71:case 72:return x-70;case 74:case 75:return x-71;
    case 77:case 78:return x-72;case 80:case 81:return x-73;
    case 83:case 84:return x-74;case 95:case 96:return x-84;
    case 98:case 99:return x-85;default:return 0;
    }
}
// BC1 RGB and BC1 RGBA use the same TPF code. Actual resources must
// always pass the renderer's existing full vk::ImageCreateInfo comparison.
inline unsigned vkCode(unsigned vk){return vk>=131&&vk<=146?(vk<133?vk-130:vk-132):0;}
inline unsigned key(unsigned w,unsigned h,unsigned levels,unsigned code){
    if(!w||!h||w>1024||h>1024||levels<3||levels>11||code<1||code>14)return 0;
    return code | (levels<<4) | (w<<8) | (h<<19);
}
inline U mix(U n){ n^=n>>30;n*=0xbf58476d1ce4e5b9ULL;n^=n>>27;n*=0x94d049bb133111ebULL;return n^(n>>31); }
// Four probes at most. A full set, stale hint or race can only lose a hint.
// Low 32 bits encode the original dimensions, levels and BC variant before
// any host mip reduction. Higher bits carry a count and the last offer frame.
inline A needs[2048]{};
inline unsigned age(U f,U v){return unsigned(f-(v>>40))&0xffffffu;}
inline unsigned quantity(U v){return unsigned(v>>32)&255u;}
inline A* find(unsigned k,unsigned n){return &needs[((unsigned(mix(k))&511u)<<2)+n];}
inline void offer(unsigned k,U f){
    if(mode.load(std::memory_order_relaxed)==3){Reserve484::offer(k,f);return;}
    if(!k)return;
    for(unsigned retry=0;retry<4;++retry){
        A* which=nullptr;U old=0;
        for(unsigned i=0;i<4;++i){
            auto* a=find(k,i);U q=a->load(std::memory_order_relaxed);
            if(unsigned(q)==k){which=a;old=q;break;}
            if(!which&&(!quantity(q)||age(f,q)>life)){which=a;old=q;}
        }
        if(!which)break;
        // Producers may race a frame boundary. Preserve a more recent offer.
        auto t=age(f,old);
        unsigned n=1;U stamp=f;
        if(unsigned(old)==k&&(t<=life||t==0xffffffu)){
            n=std::min(maxImages,quantity(old)+1);if(t==0xffffffu)stamp=old>>40;
        }
        if(which->compare_exchange_strong(old,(stamp<<40)|(U(n)<<32)|k,std::memory_order_relaxed))return;
    }
    ++dropped;
}
inline unsigned demand(unsigned k,U f,bool pop=false){
    if(mode.load(std::memory_order_relaxed)==3){
        auto r=Reserve484::peek(k,f,pop);if(pop&&r.total)++withHint;return r.total;
    }
    if(!k)return 0;
    for(unsigned i=0;i<4;++i){
        A* a=find(k,i);auto q=a->load(std::memory_order_relaxed);
        if(unsigned(q)!=k)continue;
        if(age(f,q)>life||!quantity(q))return 0;
        auto n=quantity(q);
        if(pop&&a->compare_exchange_strong(q,q-(U(1)<<32),std::memory_order_relaxed))++withHint;
        return n;
    }
    return 0;
}
// Optional timing evidence. A one-shot sampled mip match never controls
// ownership, rendering or cache validity. Hashes are discarded on shutdown.
inline A marks[32768]{};
extern "C" U xs_texture_hash483(const B*,unsigned);
inline unsigned sampleLevel(unsigned w,unsigned h,unsigned levels){
    unsigned i=0;
    while(i+1<levels&&std::max(w>>i,h>>i)>64)++i;
    return i;
}
inline unsigned size(unsigned w,unsigned h,unsigned code){
    unsigned bytes=code<=2||code==7||code==8?8:16;
    return ((w+31)/32)*((h+31)/32)*64*bytes;
}
inline void signature(unsigned k,U h,U f,bool save){
    const auto tag=mix(h^mix(k&~0xfu));
    auto& cell=marks[tag&32767u];
    auto high=(tag&~0xffffffULL)|0x1000000ULL;
    if(save){
        auto old=cell.exchange(high|(f&0xffffffu),std::memory_order_relaxed);
        if(old&&(old&~0xffffffULL)!=high)++collisions;
        ++stamps;
    }else{
        ++samples;
        auto old=cell.load(std::memory_order_relaxed);
        if((old&~0xffffffULL)!=high||!cell.compare_exchange_strong(old,0,std::memory_order_relaxed))return;
        const unsigned dt=unsigned(f-old)&0xffffffu;
        if(dt>36000)return;
        unsigned i=!dt?0:dt<6?1:dt<30?2:dt<=life?3:4;
        if(dt>life){
            if(dt<=Reserve484::lifetime)++Reserve484::lagged;else ++Reserve484::extremelyOld;
        }
        ++ages[i];++frameAges[i];
    }
}
inline unsigned le32(const B* p){unsigned v;std::memcpy(&v,p,4);return v;}
inline unsigned le16(const B* p){std::uint16_t v;std::memcpy(&v,p,2);return v;}
// Inspect only the bytes produced in the first successful inflate call.
// Ignore incomplete tables, unsupported formats, cubes and non-tiled input.
inline void decode(const B* p,U n,bool complete){
    if(!mode.load(std::memory_order_relaxed)||!p||n<16||std::memcmp(p,"TPF\0",4)||p[12]!=4)return;
    ++headers;
    const unsigned entries=le32(p+8);
    if(!entries||entries>64)return;
    const unsigned table=16+36*entries;
    if(n<table){++split;return;}
    const auto now=serial.load(std::memory_order_relaxed);
    for(unsigned j=0;j<entries;++j){
        const auto* e=p+16+j*36;
        const unsigned off=le32(e),length=le32(e+4),w=le16(e+12),h=le16(e+14),m=e[10];
        auto code=format(le32(e+32)),k=key(w,h,m,code);
        if(!k||e[9]!=0||le32(e+16)!=1||le32(e+20)!=13||off<table||off>0x4000000u||
           (1u<<(m-1))>std::max(w,h)||(complete&&U(off)+length>n))continue;
        unsigned total=0,at=0,len=0;
        auto pick=sampleLevel(w,h,m);
        for(unsigned i=0;i<m;++i){
            auto s=size(std::max(1u,w>>i),std::max(1u,h>>i),code);
            if(i==pick){at=total;len=s;}
            total+=s;
        }
        if(total!=length||!len||len>4096)continue;
        ++accepted;
        offer(k,now);
        if(U(off)+at+len<=n)signature(k,xs_texture_hash483(p+off+at,len),now,true);
        else ++split;
    }
}
inline void output(const B* first,unsigned capacity,const B* next,U bytes,int rc){
    if((rc==0||rc==1)&&first&&bytes>=16&&bytes<=capacity&&first+bytes==next)decode(first,bytes,rc==1);
}
inline void upload(unsigned w,unsigned h,unsigned levels,unsigned vk,unsigned m,unsigned bytes,U hash){
    if(!mode.load(std::memory_order_relaxed))return;
    unsigned c=vkCode(vk),k=key(w,h,levels,c);
    if(!k||m!=sampleLevel(w,h,levels)||bytes!=size(std::max(1u,w>>m),std::max(1u,h>>m),c))return;
    signature(k,hash,serial.load(std::memory_order_relaxed),false);
}
inline void reset(){
    Reserve484::reset();
    for(auto& v:needs)v.store(0,std::memory_order_relaxed);
    for(auto& v:marks)v.store(0,std::memory_order_relaxed);
}
inline void report(U tick,U made){
    auto f=serial.fetch_add(1,std::memory_order_relaxed);
    if(!mode.load(std::memory_order_relaxed))return;
    if(mode.load(std::memory_order_relaxed)==3)Reserve484::report(tick,made,f);
    U a[5];
    for(unsigned i=0;i<5;++i)a[i]=frameAges[i].exchange(0,std::memory_order_relaxed);
    U used=stocked.exchange(0),hit=withHint.exchange(0),built=preloaded.exchange(0);
    if(made>=48||f%240==0)
        std::printf("XsAhead483 tick=%llu frame=%llu made=%llu hinted=%llu consumed=%llu added=%llu same=%llu f1_5=%llu f6_29=%llu f30_120=%llu older=%llu\n",
            tick,f,made,hit,used,built,a[0],a[1],a[2],a[3],a[4]);
    if(f%240==0)
        std::printf("XsLoad483 tick=%llu tpf=%llu hints=%llu partial=%llu lost=%llu fingerprints=%llu collisions=%llu uploads=%llu same=%llu f1_5=%llu f6_29=%llu f30_120=%llu older=%llu built=%llu used=%llu swapped=%llu\n",
            tick,headers.load(),accepted.load(),split.load(),dropped.load(),stamps.load(),collisions.load(),samples.load(),
            ages[0].load(),ages[1].load(),ages[2].load(),ages[3].load(),ages[4].load(),forecasts.load(),consumed.load(),trades.load());
}
} // namespace Ahead483
