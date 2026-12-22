// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <cstdio>
#include <algorithm>
#include <iterator>
#include <atomic>
#include <cmath>
#include "guide299.h"
#include "pose405.h"
#include "model411.h"
namespace Map405 {
using U=std::uint64_t;
struct Entry { U stamp; unsigned offset,bytes,width,id; };
struct Model { unsigned first,end,start,count; };
struct Point {float x,y,z;};
#include "keys405.h"
inline const Entry *Find(U h,unsigned n,unsigned width){
    auto it=std::lower_bound(std::begin(order),std::end(order),h,
        [](unsigned i,U val){return entries[i].stamp<val;});
    for(;it!=std::end(order) && entries[*it].stamp==h;++it){
        const auto& e=entries[*it];
        if(e.bytes==n && e.width==width)return &e;
    }
    return nullptr;
}
static_assert(std::size(models)==Load407::count);
#include "rolling416.h"
struct Plan {
    Rolling416 roll;
    U inline411=0,miss411=0,base411=0;unsigned report411=0;
    U previous[Load407::count]{};
    U early407=0,just407=0,moved407=0,none407=0,long407=0,late407=0;
    unsigned anchors407=0;
    void Link(unsigned id,U base,unsigned n,unsigned f){
        auto word=Reg411::model[id].load(std::memory_order_acquire);
        auto meta=Reg411::header[id].load(std::memory_order_acquire);
        if(meta && Load407::Base(meta)==base)inline411+=n;
        if(word && Load407::Base(word)!=base && report411<12){
            ++report411;
            std::printf("XsOffset411 f=%u id=%u delta=%lld\n",f,id,(long long)(base-Load407::Base(word)));
        }
        if(!word){none407+=n;return;}
        if(Load407::Base(word)!=base){moved407+=n;return;}
        const auto age=f-Load407::When(word);
        if(age<=2 || age>0x7fffffff)just407+=n;
        else if(age<16)late407+=n;
        else if(age<120)early407+=n;
        else long407+=n;
    }
    struct Anchor {U base;unsigned seen,until,start;};
    Anchor anchors[std::size(models)]{};
    unsigned cursor=0;
    U match=0,matchedBytes=0,planned=0,ready=0,used=0,cost=0,busy=0,wrong=0,late=0,lead=0,saved=0,dropped=0;
    unsigned staged=0,taken=0,seen=0,prev=0;
    void Observe(U at,unsigned bytes,unsigned width,U stamp,unsigned f){
        if(!stamp || bytes<16384 || at<(U(1)<<36) || at>=(U(1)<<36)+(U(8)<<30))return;
        ++seen;
        const auto* e=Find(stamp,bytes,width);
        if(Load407::Mode())roll.Observe(e,at,bytes,f);
        if(!e || at<e->offset)return;
        auto& a=anchors[e->id];auto& m=models[e->id];
        ++match;matchedBytes+=bytes;
        auto base=at-e->offset;
        if(Load407::Mode()){
            Link(e->id,base,bytes,f);
            return; // isolate loader hints from the old first-draw predictor
        }
        if(base!=a.base || f>a.until)a={base,f,f+480,m.first};
        else if(f==a.seen)late+=bytes;
        else if(f>a.seen+1)lead+=bytes;
    }
    bool Next(unsigned f,XsForecast::Shape& shape){
        // Scan a bounded slice per frame. A single spatial test per candidate model.
        const float x=px.load(std::memory_order_relaxed),y=py.load(std::memory_order_relaxed),z=pz.load(std::memory_order_relaxed);
        for(unsigned n=0;n<96;++n){
            auto i=cursor;cursor=(cursor+1)%unsigned(std::size(models));
            auto& a=anchors[i];const auto& m=models[i];
            if(Load407::Mode()==2){
                const U word=Reg411::model[i].load(std::memory_order_acquire);
                if(previous[i]!=word){
                    previous[i]=word;
                    if(word){
                        const auto loaded=Load407::When(word);
                        a={Load407::Base(word),loaded,loaded+5400,m.first};
                        ++anchors407;
                    }else a={};
                }
            }
            if(!a.base || f<=a.seen || f>a.until || a.start>=m.end)continue;
            bool near=false;
            for(unsigned k=m.start;k<m.start+m.count;++k){
                auto p=points[k];float dx=x-p.x,dy=y-p.y,dz=z-p.z;
                if(dx*dx+dy*dy+dz*dz<=48.f*48.f){near=true;break;}
            }
            if(!near)continue;
            while(a.start<m.end){
                auto& e=entries[a.start++];
                if(e.bytes<65536 || e.bytes>3*1024*1024)continue;
                shape={a.base+e.offset,e.stamp,e.bytes,e.width};
                if(shape.Valid() && shape.at>=(U(1)<<36) && shape.at+shape.bytes<=(U(1)<<36)+(U(8)<<30))return true;
            }
        }
        return false;
    }
    void Report(unsigned f,U volume){
        if(f-prev<120 && volume<8*1024*1024)return;
        prev=f;
        if(Load407::Mode()){
            using namespace Load407;
            std::printf("XsReg411 f=%u calls=%u flver=%u known=%u published=%u invalid=%u contiguous=%u inlineKiB=%llu\n",f,
               Reg411::calls.load(),Reg411::files.load(),Reg411::found.load(),Reg411::published.load(),
               Reg411::invalid.load(),Reg411::joined.load(),inline411>>10);
            std::printf("XsLoad407 f=%u active=%d streams=%u ids=%u sizeonly=%u split=%u outside=%u anchors=%u unseenKiB=%llu movedKiB=%llu shortKiB=%llu midKiB=%llu earlyKiB=%llu longKiB=%llu\n",
                f,Mode()==2,ends.load(),hits.load(),other.load(),split.load(),outside.load(),anchors407,
                none407>>10,moved407>>10,just407>>10,late407>>10,early407>>10,long407>>10);
        }
        std::printf("XsMap405 f=%u enabled=%d seen=%u matched=%llu matchKiB=%llu sameKiB=%llu leadKiB=%llu plans=%llu staged=%u taken=%u stagedKiB=%llu usedKiB=%llu busy=%llu mismatch=%llu us=%llu lost=%llu\n",f,int(Enabled()),seen,match,matchedBytes>>10,late>>10,lead>>10,planned,staged,taken,ready>>10,used>>10,busy,wrong,cost,dropped);
    }
};
}
