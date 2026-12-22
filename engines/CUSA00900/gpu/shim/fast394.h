// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <x86intrin.h>
#include <cstdint>
#include <cstring>
namespace XsStream {
using Byte=unsigned char;
// Sources are validated read-only mappings for the lifetime of this call.
// The destination is a separate, already allocated coherent upload range.
// Only aligned whole destination lines use streaming stores.
template<bool ahead>
inline void Send(Byte* dst,const Byte* src,size_t n) noexcept {
    if(n<4096 || (uintptr_t(dst)&63)) { std::memcpy(dst,src,n);return; }
    const size_t end=n&~size_t(127);
    for(size_t i=0;i<end;i+=128){
        if constexpr(ahead) {
            if(end-i>1024) {
                _mm_prefetch(reinterpret_cast<const char*>(src+i+1024),_MM_HINT_NTA);
                _mm_prefetch(reinterpret_cast<const char*>(src+i+1088),_MM_HINT_NTA);
            }
        }
        __m128i cache[8];
        #pragma unroll
        for(unsigned j=0;j!=8;++j) cache[j]=_mm_loadu_si128(
                              reinterpret_cast<const __m128i*>(src+i+16*j));
        #pragma unroll
        for(unsigned j=0;j!=8;++j) _mm_stream_si128(
                              reinterpret_cast<__m128i*>(dst+i+16*j),cache[j]);
    }
    if(n>end)std::memcpy(dst+end,src+end,n-end);
    _mm_sfence();
}
// Leave small or unaligned copies to the CRT. Finish independent cache
// lines before this worker publishes its completion to the recorder.
inline void Transfer(Byte* dst,const Byte* src,size_t n) noexcept {
    if(n<16384 || (uintptr_t(dst)&63)){std::memcpy(dst,src,n);return;}
    Send<true>(dst,src,n);
}
}
