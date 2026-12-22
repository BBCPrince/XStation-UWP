// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <algorithm>
namespace XsClear {
// Record the same pattern repeatedly from a single immutable ring slice. The
// source can overlap itself, the destinations never do. Callers own the slice
// through completion of the submission, like any other upload.
constexpr uint64_t MaxBytes=65536;
constexpr uint32_t RegionLimit=16;
inline uint64_t PatternSize(uint64_t bytes) {
    return std::min(bytes,MaxBytes);
}
inline void Write(unsigned char* out,uint64_t length,uint32_t value) {
    std::fill_n(reinterpret_cast<uint32_t*>(out),length/4,value);
}
template<typename Region,typename Emit>
inline void Send(uint64_t src,uint64_t dst,uint64_t bytes,Emit emit) {
    if(!bytes)return;
    if(bytes<=MaxBytes) {
        const Region one{src,dst,bytes};
        emit(&one,1);
        return;
    }
    Region batch[RegionLimit];
    unsigned n=0;
    while(bytes) {
        const uint64_t size=PatternSize(bytes);
        batch[n++]=Region{src,dst,size};
        dst+=size;
        bytes-=size;
        if(!bytes || n==RegionLimit){
            emit(batch,n);
            n=0;
        }
    }
}
}
