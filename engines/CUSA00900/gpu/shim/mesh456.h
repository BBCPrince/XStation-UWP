// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
namespace XsMesh456 {
using U=std::uint64_t;
constexpr U MiB=1ull<<20;
constexpr bool ActiveSuffix(U now,U born,U used,U tail,U bytes,U size,U leased,bool rolling) {
    return !rolling && !leased && bytes && tail && !(tail&255) && !(size&255)
        && tail<size && bytes<=size-tail && born<=used && used<=now && now-used<=120;
}
constexpr bool Burst(U live,U available,bool valid,bool demand) {
    return demand && valid && live>=512*MiB && live<544*MiB &&
           available>=392*MiB && available<480*MiB;
}
static_assert(!ActiveSuffix(3000,0,2980,256,257,512,0,false));
static_assert(ActiveSuffix(3000,0,2980,256,256,512,0,false));
static_assert(!ActiveSuffix(3000,0,2879,256,256,512,0,false));
static_assert(!ActiveSuffix(3000,0,2980,256,256,512,1,false));
static_assert(!ActiveSuffix(3000,0,2980,256,256,512,0,true));
static_assert(Burst(536*MiB,392*MiB,true,true));
static_assert(!Burst(544*MiB,392*MiB,true,true));
static_assert(!Burst(512*MiB,391*MiB,true,true));
static_assert(!Burst(512*MiB,392*MiB,false,true));
static_assert(!Burst(512*MiB,392*MiB,true,false));
}
