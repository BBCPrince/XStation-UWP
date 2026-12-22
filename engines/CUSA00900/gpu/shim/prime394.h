// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <cstdio>

namespace XsPrime {
using U=std::uint64_t;
constexpr U Nonzero(U key) noexcept { return key?key:1; }

// Hash only the immutable hash array serialized by this draw. Never cache
// an image, view, layout or dependency. All of those can still change.
struct Hint {
    const void* stage{};
    const void* hashes{};
    unsigned count{};
    U key{};
    constexpr U Get(const void* s,const void* h,unsigned n)const noexcept {
        return key && stage==s && hashes==h && count==n?key:0;
    }
};
struct Packet {
    Hint hint[2]{};
    bool active=false;
    constexpr void Clear() noexcept {hint[0].key=0;hint[1].key=0;active=false;}
};
inline thread_local Packet packet;
struct Metrics {
    unsigned eligible=0,prefetched=0,used=0,checked=0,bad=0;
    U old[6]{};
    bool disabled=false;
    void Report(unsigned g,U hit,U miss,U conflict,U generation,U image,U fresh) {
        U now[]={hit,miss,conflict,generation,image,fresh};
        unsigned delta[6];
        for(unsigned i=0;i<6;++i){delta[i]=unsigned(now[i]-old[i]);old[i]=now[i];}
        std::printf("XsPrime group=%u on=%d eligible=%u pre=%u used=%u check=%u bad=%u hit=%u miss=%u other=%u gen=%u image=%u new=%u\n",
            g,int(!disabled),eligible,prefetched,used,checked,bad,
            delta[0],delta[1],delta[2],delta[3],delta[4],delta[5]);
        eligible=prefetched=used=checked=bad=0;
    }
};
// Only stage B updates the counters. Submission reads them after DrainDrawPipe.
inline Metrics stats;
}
