// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <algorithm>
namespace XsPage400 {
using U=std::uint64_t;
inline constexpr U Page=4096;
inline constexpr U Slots=1u<<19;
// Maintain the same 2 GiB collision distance as the earlier 64 KiB stamps.
// Every arena is stamped in full before use. Unknown slots force staging.
// A colliding writer can only move the required completion tick forward.
struct Writers {
 U ticks[Slots]{};
 void Stamp(U address,U bytes,U tick) noexcept {
    if(!bytes || !tick)return;
    const U first=address>>12;
    const U z=bytes-1>~U(0)-address ? ~U(0)>>12 : (address+bytes-1)>>12;
    const U n=std::min<U>(Slots,z-first+1);
    for(U i=0;i<n;++i){
        auto& t=ticks[(first+i)&(Slots-1)];
        if(tick>t)t=tick;
    }
 }
 U Last(U address,U bytes) const noexcept {
    if(!bytes || bytes-1>~U(0)-address)return ~U(0);
    const U first=address>>12, end=(address+bytes-1)>>12;
    U result=0;
    for(U i=0;i<=end-first && i<Slots;++i){
       const auto value=ticks[(first+i)&(Slots-1)];
       if(!value)return ~U(0);
       result=std::max(value,result);
    }
    return result;
 }
 void Reset() noexcept {std::fill_n(ticks,Slots,U(0));}
};
template<class R,class Latest,class Done>
R Select(R full,U start,U bytes,U current,Latest last,Done ready) {
    if(!bytes || start<full.a || start>=full.z || bytes>full.z-start ||
       (full.a|full.z)&(Page-1) || full.z-full.a<=Page) return full;
    const U tail=(start+bytes-1)&~(Page-1);
    const R need{start&~(Page-1),full.z-tail<=Page?full.z:tail+Page};
    if(need.a==full.a && need.z==full.z)return full;
    const U mine=last(need.a,need.z);
    if(mine>=current)return full;
    const U all=last(full.a,full.z);
    // Only shorten the window if an unrelated page would add a wait.
    // No writer at all on the requested pages means nothing to download.
    if(all<=mine || (all<current && ready(all)))return full;
    return need;
}
}
