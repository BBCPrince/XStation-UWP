// SPDX-License-Identifier: GPL-2.0-or-later
// XStation world-load history reset. Based on the FX target identification in
// deadinside28/bloodborne_pc, commit 0fc2921c45f8ff3900f6bfa43a299e9a4f532af4
// (gpu/shim/bbport_fx_init_clear.h and gpu/games/bloodborne/hooks_effects.cpp,
// Copyright 2026 bbport contributors, GPL-2.0-or-later).
#pragma once
#include <cstdint>
#include <cstddef>
#include <array>
#include <span>
#include <cstring>
namespace XsHistory {
using Word=std::uint32_t;
using Addr=std::uint64_t;
constexpr std::size_t bytes=32768;
constexpr std::size_t count=bytes/sizeof(Word);
constexpr std::size_t packet=count+4;
constexpr Addr clear=0x2168630;
constexpr Addr calls[]={0xebbc86,0xebbca4,0xebbcc2};
using Descriptor=std::array<Word,11>;
using Color=std::array<float,4>;
// Use only the confirmed single-mip RG16_FLOAT layout. Two stored channels,
// both black: a zero is the exact clear value at every possible tile offset.
// A different layout goes through the game's own clear implementation.
constexpr Addr Target(const Descriptor& d,const Color& c) {
    if(c[0]!=0.f||c[1]!=0.f||c[2]!=0.f||c[3]!=1.f||!d[0])return 0;
    constexpr Word fields[]={0x00f0000f,0x7f,0,0x00060714,0x000001ce,0x20002,0,0,0,0};
    for(unsigned i=1;i<d.size();++i)if(d[i]!=fields[i-1])return 0;
    Addr dst=Addr(d[0])<<8;
    if(dst<0x10000 || dst>((Addr(1)<<40)-bytes))return 0;
    return dst;
}
inline bool Match(const unsigned char* image,Addr n) {
    if(!image || n<=clear)return false;
    for(const auto off:calls) {
        if(off+5>n || image[off]!=0xe8)return false;
        std::int32_t relative=0;
        std::memcpy(&relative,image+off+1,4);
        if(relative!=std::int32_t(clear-off-5))return false;
    }
    return true;
}
constexpr bool Make(Addr dest,std::span<Word> out) {
    if(out.size()!=packet || dest<0x10000 || (dest&255u) ||
       dest>((Addr(1)<<40)-bytes))return false;
    constexpr Word op=0x37;
    out[0]=0xC0000000u|(Word(packet-2)<<16)|(op<<8);
    out[1]=5u<<8; // incrementing memory write
    out[2]=Word(dest);out[3]=Word(dest>>32);
    for(std::size_t i=4;i<packet;i++)out[i]=0;
    return true;
}
} // XsHistory
