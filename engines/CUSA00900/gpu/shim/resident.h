// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "crowd.h"
namespace Crowd {
namespace Resident {
// The dense arena still comes from GetArena on every lookup. Entries certify
// coverage of the backing intervals only. Dirty bits are always re-read.
inline std::atomic<U> lifetime{1};
inline void Forget(){lifetime.fetch_add(1,std::memory_order_release);}
struct Line {
    const void* arena;
    U first,last,epoch;
};
inline thread_local Line table[512]{};
inline thread_local unsigned test;
template<class R,class Ensure>
inline void Cover(const void* arena,U low,U high,R& ranges,Ensure ensure) {
    const U epoch=lifetime.load(std::memory_order_acquire);
    auto& line=table[(low*0x9e3779b97f4a7c15ULL)>>(64-9)];
    if (line.epoch==epoch && line.first==low && line.last>=high && line.arena==arena) {
        ++stats.extra[9];
        if (!Measuring() || (++test&127u))return;
        ++stats.validate;
        bool gap=false;
        ranges.ForEachGap(low,high+1,[&](auto,auto){gap=true;});
        if (!gap)return;
        ++stats.bad;
        Forget();
    }
    ++stats.extra[10];
    ensure();
    line={arena,low,high,epoch};
}
}
}
