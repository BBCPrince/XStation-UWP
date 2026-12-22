// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include <x86intrin.h>
namespace XsIndex {
template<class T>
inline __m128i Max(__m128i a,__m128i b) noexcept{
    static_assert(sizeof(T)==2 || sizeof(T)==4);
    if constexpr(sizeof(T)==2)return _mm_max_epu16(a,b);
    else return _mm_max_epu32(a,b);
}
// Read each element exactly once. Publish the very same bits to the
// coherent upload and to the unsigned reduction; never reload the upload.
// No out-of-span vector access, even for a draw at the end of a mapping.
template<class T>
uint32_t Emit(unsigned char* dst,const unsigned char* src,size_t n) noexcept {
    __m128i peak[4]={};
    const bool nt=(uintptr_t(dst)&63)==0 && n>=16384;
    size_t i=0;
    for(;i+64<=n;i+=64){
        #pragma unroll
        for(unsigned k=0;k<4;k++){
            const auto x=_mm_loadu_si128(reinterpret_cast<const __m128i*>(src+i+16*k));
            auto out=reinterpret_cast<__m128i*>(dst+i+16*k);
            if(nt)_mm_stream_si128(out,x);
            else _mm_storeu_si128(out,x);
            peak[k]=Max<T>(peak[k],x);
        }
    }
    const auto reduced=Max<T>(Max<T>(peak[0],peak[1]),Max<T>(peak[2],peak[3]));
    T lanes[16/sizeof(T)];
    _mm_storeu_si128(reinterpret_cast<__m128i*>(lanes),reduced);
    T maxv=0;
    for(auto v:lanes)if(v>maxv)maxv=v;
    for(;i<n;i+=sizeof(T)){
        T v;
        std::memcpy(&v,src+i,sizeof(v));
        std::memcpy(dst+i,&v,sizeof(v));
        if(v>maxv)maxv=v;
    }
    if(nt)_mm_sfence();
    return uint32_t(maxv);
}
}
