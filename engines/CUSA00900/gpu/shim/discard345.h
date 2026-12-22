// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace XsRelease {
// All ranges here are half-open and in blocks. Backing offsets are bytes.
struct Cut { std::uint64_t start,end; };

template<class List>
void Remove(List& residents, std::vector<Cut>& cuts, unsigned shift) {
    if (residents.Empty() || cuts.empty()) return;
    std::sort(cuts.begin(),cuts.end(),[](Cut a, Cut b){return a.start<b.start;});
    List kept;
    kept.Reserve(residents.Size()+cuts.size());
    std::size_t j=0;
    for (const auto& src : residents) {
        while (j<cuts.size() && cuts[j].end<=src.start) ++j;
        auto emit=[&](std::uint64_t first,std::uint64_t end) {
            auto part=src;
            part.start=first;
            part.end=end;
            part.offset+=(first-src.start)<<shift;
            kept.Add(part);
        };
        std::uint64_t pos=src.start;
        for (std::size_t k=j;k<cuts.size() && cuts[k].start<src.end;++k) {
            const auto cut=cuts[k];
            if (cut.end<=pos || cut.start>=cut.end) continue;
            if (pos<cut.start) emit(pos,cut.start);
            pos=cut.end;
            if (pos>=src.end) break;
        }
        if (pos<src.end) emit(pos,src.end);
    }
    residents=std::move(kept);
}
}
