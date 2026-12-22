// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>

namespace XsSlice {
using U=std::uint64_t;
constexpr U MiB=U(1)<<20;
struct Limit { unsigned count=0; U bytes=128*MiB; };
// Limit the amount of optional work entering the deferred-deletion queue.
// Apply only to idle, CPU-authoritative arenas. An allocation failure,
// a low memory reserve and the ordinary GPU writeback path retain priority.
struct Idle {
    U started=0;
    U left=0;
    unsigned calls=0;
    void Start(U now){started=now;left=128*MiB;calls=0;}
    Limit Next(bool measured,U room,bool allow) {
        ++calls;
        if(!measured || !allow || room<544*MiB || calls>72) return {0,left};
        if(room<640*MiB) return {18,left};
        return {8,left};
    }
    void Finish(const Limit& cap,unsigned count,U bytes){
        if(!cap.count || count<cap.count || bytes>=left)left=0;
        else left-=bytes;
    }
};
}
