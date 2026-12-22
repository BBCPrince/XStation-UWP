// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <iterator>
namespace Load407 {
using U=std::uint64_t;
struct ID {U key;unsigned model;};
#include "digest407.h"
constexpr U low=U(1)<<36, span=U(1)<<33;
inline std::atomic<U> last[count]{};
inline std::atomic<unsigned> frame{},ends{},hits{},outside{},other{},split{};
inline int Setting421(){
    static int m=[]{
        auto* root=std::getenv("BB_GPU_USER_DIR");
        if(!root)return 0;
        auto* f=std::fopen((std::string(root)+"\\xs-load407.on").c_str(),"rb");
        if(!f)return 0;
        int v=std::fgetc(f);std::fclose(f);
        return v=='5'?6:v=='4'?5:v=='3'?4:v=='2'?3:v=='1'?2:v=='0'?1:0;
    }();
    return m;
}
inline int Mode(){ const auto v=Setting421();return v>=3?2:v; }
inline bool Elastic421(){return Setting421()>=3;}
inline bool Focus422(){return Setting421()>=4;}
inline bool RetireStripe423(){return Setting421()>=5;}
inline bool Small424(){return Setting421()==6;}
template<std::size_t N> inline unsigned Lookup(const ID (&t)[N],U key){
    unsigned a=0,b=N;
    while(a<b){unsigned i=(a+b)/2;if(t[i].key<key)a=i+1;else b=i;}
    return a<N && t[a].key==key?t[a].model:count;
}
// Only observe metadata at successful stream end. No guest reads on this thread.
// Stream output can be segmented, so the address remains an untrusted hint.
inline void Finish(U end,U bytes,U in,U sum,bool multipart){
    if(bytes<16384 || bytes>0xffffffffULL || !Mode())return;
    ++ends;
    unsigned k=Lookup(sums,(bytes<<32)|unsigned(sum));
    if(k==count){
        if(in<=0xffffffffULL && Lookup(sizes,(bytes<<32)|in)!=count)++other;
        return;
    }
    ++hits;
    if(multipart)++split;
    const U f=frame.load(std::memory_order_relaxed);
    if(end<low+bytes || end>low+span){++outside;last[k].store(0,std::memory_order_release);return;}
    // Single atomic publication. A later load of the same model supersedes it.
    last[k].store(((f+1)<<33)|(end-bytes-low),std::memory_order_release);
}
inline U Base(U word){return low+(word&(span-1));}
inline unsigned When(U word){return unsigned(word>>33)-1;}
}
