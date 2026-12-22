// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <algorithm>

namespace XsShelf {
using U=std::uint64_t;
constexpr U MiB=U(1)<<20;
// No new allocations. The normal ten-slab ceiling applies throughout.
// A new prediction may extend the lease of a still-reserved upload slab,
// never turn an ordinary slab into a reserved slot or resurrect a freed one.
struct Lease {
    U until=0;
    void Place(U now) {
        until=std::max(until,now+18000);
    }
    template<class Item,class Shape>
    bool Predict(U now,const Item& live,const Shape& wanted) {
        if (now>=until || !live.speculative || live.size!=wanted.bytes ||
            live.width!=wanted.width || !live.witness || live.witness!=wanted.stamp) return false;
        const auto end=now+8500;
        if(end<=until)return false;
        until=end;return true;
    }
    bool Keep(U now,U available,U size) const {
        return now<until && available>=608*MiB && size<800*MiB;
    }
};
}
