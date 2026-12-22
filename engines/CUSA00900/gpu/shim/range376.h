// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
namespace XsReadWindow {
using U=std::uint64_t;
struct Range{ U a,z; };
inline constexpr U Stripe=65536;
// The existing last-writer table describes entire 64 KiB stripes. Only
// omit whole stripes outside the demand. The memory tracker and download
// path keep all ownership transitions and verification callbacks unchanged.
template<class Latest,class Done>
Range Select(Range full,U address,U length,U current,Latest last,Done free){
    if(!length||full.z<=full.a||address<full.a||address>=full.z||
       length>full.z-address||((full.a|full.z)&4095)||full.z-full.a<=Stripe)
        return full;
    const auto tail=(address+length-1)&~(Stripe-1);
    Range need{std::max(full.a,address&~(Stripe-1)),
               full.z-tail<=Stripe?full.z:tail+Stripe};
    if(need.a==full.a && need.z==full.z)return full;
    const U writer=last(need.a,need.z);
    if(!writer || writer>=current || !free(writer))return full;
    const U all=last(full.a,full.z);
    if(all<=writer || (all<current && free(all)))return full;
    return need;
}
}
