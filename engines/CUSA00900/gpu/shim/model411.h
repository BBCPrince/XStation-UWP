// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "load407.h"
#include <cstring>
namespace Reg411 {
using namespace Load407;
#include "heads411.h"
inline std::atomic<U> model[count]{},header[count]{};
inline std::atomic<unsigned> calls{},files{},found{},published{},invalid{},joined{};
inline unsigned Identify(const unsigned char* ptr){
    if(!ptr || std::memcmp(ptr,"FLVER",5))return count;
    U h=0x9e3779b97f4a7c15ULL;
    for(unsigned i:{0,16,40,64,88,120}){
        U w;std::memcpy(&w,ptr+i,8);
        h=(h^w)*0xd6e8feb86659fd93ULL;h^=h>>27;
    }
    return Lookup(signatures,h);
}
inline void Publish(unsigned id,U hdr,U vertex,unsigned skip,unsigned bytes){
    if(id>=count || skip<128 || bytes<16384)return;
    const U f=U(frame.load(std::memory_order_relaxed))+1;
    const U head=(hdr>=low && hdr<low+span)?((f<<33)|(hdr-low)):0;
    header[id].store(head,std::memory_order_release);
    if(vertex==hdr+skip)++joined;
    if(vertex<low+skip || vertex>low+span-bytes || (vertex&1)){
        model[id].store(0,std::memory_order_release);++invalid;return;
    }
    model[id].store((f<<33)|(vertex-skip-low),std::memory_order_release);
    ++published;
}
}
