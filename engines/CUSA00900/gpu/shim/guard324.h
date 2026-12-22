// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <algorithm>

namespace XsGuard {
// All intervals are [begin, end), in dense arena pages. Initial required
// bounds own every resident block migrated during this allocation. Never
// acquire a neighbour that the current request does not already replace.
struct Edges {
    std::uint64_t low, high;
    template<class Allowed>
    void Cover(std::uint64_t bound, std::uint64_t budget, std::uint64_t quarter,
               std::uint64_t prefer_low, std::uint64_t prefer_high, Allowed allowed) {
        using N=std::uint64_t;
        if (!budget || low>=high || high>bound) return;
        bool left=true,right=true;
        const auto extend=[&](bool back,N count) {
            while(budget && count--) {
                if(back) {
                    if(!right || high==bound || !allowed(high)){right=false;break;}
                    ++high;
                } else {
                    if(!left || !low || !allowed(low-1)){left=false;break;}
                    --low;
                }
                --budget;
            }
        };
        // Retain paid-for slack where possible, concentrating on the trailing
        // side of streaming ranges. A small leading strip covers negative growth.
        extend(true,prefer_high>high?prefer_high-high:0);
        extend(false,low>prefer_low?low-prefer_low:0);
        extend(false,std::min(quarter,budget/4));
        extend(true,budget);
        extend(false,std::min(quarter,budget));
    }
};
}
