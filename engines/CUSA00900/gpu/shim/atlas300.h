// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "guide299.h"
#include <cstring>
#include <string>
namespace XsForecast {
// Cache only geometry hints. The in-memory version contains no host
// pointers, page contents, keys or save data. The on-disk representation
// stores bounded guest offsets, shapes and sampled content fingerprints.
struct Atlas {
    static constexpr U Magic=UINT64_C(0x314f45475358);
    static constexpr U Base=U(1)<<32;
    static constexpr unsigned Limit=6, MaxWords=3+Limit*(1+768*3);
    unsigned changed=0;
    bool opened=false;
    using Packed=std::vector<U>;
    static U Digest(const Packed& w){
        U z=UINT64_C(0xd6e8feb86659fd93);
        for(size_t i=1;i<w.size();++i)z=(z^w[i])*UINT64_C(0x9e3779b185ebca87)+(z>>28);
        return z;
    }
    static bool Safe(const Shape& x){
        return x.Valid() && x.at>=Base && x.at<(U(1)<<40)-x.bytes &&
               !(x.at&1);
    }
    static Packed Encode(const Plan& p){
        Packed v{0,Magic,0};
        v.reserve(256);
        for(const auto& shape:p.patterns){
            if(v[2]>=Limit)break;
            auto i=v.size();v.push_back(0);
            U cues=0,targets=0;
            auto write=[&](const Shape& x,U hash){
                v.push_back(x.at-Base);v.push_back(x.Key());v.push_back(hash);
            };
            for(auto& x:shape.cues)if(Safe(x)&&cues<256){write(x,0);++cues;}
            for(auto& x:shape.targets)if(Safe(x)&&x.stamp&&targets<512){write(x,x.stamp);++targets;}
            if(cues<6||targets<6){v.resize(i);continue;}
            v[i]=(cues<<32)|targets;++v[2];
        }
        v[0]=Digest(v);
        return v;
    }
    static bool Decode(const Packed& v,Plan& p){
        if(v.size()<4||v.size()>MaxWords||v[1]!=Magic||v[0]!=Digest(v)||!v[2]||v[2]>Limit)return false;
        std::deque<Pattern> next;
        size_t off=3;
        for(U n=0;n<v[2];++n){
            if(off>=v.size())return false;
            unsigned cues=v[off]>>32,targets=unsigned(v[off]);++off;
            if(cues<6||cues>256||targets<6||targets>512||off+3*(cues+targets)>v.size())return false;
            auto& pat=next.emplace_back();
            U last=0;
            for(unsigned i=0;i<cues+targets;++i){
                U pos=v[off++],key=v[off++],hash=v[off++];
                if(pos>=(U(1)<<40)||key>(U(4*MiB)*8+4))return false;
                Shape x{pos+Base,hash,unsigned(key>>3),unsigned(key&7)};
                if(!Safe(x))return false;
                if(i<cues){
                    if(hash||key<=last)return false;
                    pat.cues.push_back(x);last=key;
                }else{
                    if(!hash||x.bytes<32768)return false;
                    pat.targets.push_back(x);
                }
            }
        }
        if(off!=v.size())return false;
        p.patterns.swap(next);
        return true;
    }
#ifndef XS_GEOMETRY_FILE_TEST
    void Load(Plan& p,bool trace){
        if(opened)return;
        opened=true;
        auto count=xs_geo_read(nullptr,MaxWords*8);
        if(!count || count>MaxWords*8 || count%8)return;
        Packed w(count/8);
        if(xs_geo_read(w.data(),count)!=count||!Decode(w,p))return;
        if(trace)std::printf("XsAtlas loaded=%u bytes=%u\n",unsigned(p.patterns.size()),count);
    }
    void Update(Plan& p,unsigned f,unsigned volume,bool trace){
        if(!p.patterns.empty() && p.patterns.front().learned==f && f>0)changed=f;
        // Delay persistence until a quiet frame outside the upload burst.
        if(!changed || f-changed<75 || volume || !p.todo.empty())return;
        changed=0;
        const auto v=Encode(p);
        if(!v[2])return;
        const auto before=std::chrono::steady_clock::now();
        const int ok=xs_geo_write(v.data(),unsigned(8*v.size()));
        if(trace)std::printf("XsAtlas saved=%u bytes=%u us=%llu\n",ok?unsigned(v[2]):0u,unsigned(v.size()*8),
             (unsigned long long)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-before).count());
    }
#endif
};
}
