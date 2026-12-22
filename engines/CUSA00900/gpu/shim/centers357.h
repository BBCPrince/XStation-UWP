// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// Only offsets from the existing validated geometry hint table. Never read
// or change guest bytes. A single scene gets one vote for a given region.
namespace XsForecast {
inline void MapGeometry(const Plan& plan,unsigned char* zones,unsigned n,std::uint64_t base) {
    std::array<unsigned char,512> touched{};
    if(n>touched.size() || !zones)return;
    for(const auto& pattern:plan.patterns){
        touched.fill(0);
        for(const auto& x:pattern.targets){
            if(!x.Valid()||!x.stamp||x.at<base)continue;
            const auto k=(x.at-base)>>24;
            if(k>=n)continue;
            touched[k]=1;
        }
        for(unsigned k=0;k<n;++k)if(touched[k] && zones[k]<255)++zones[k];
    }
}
}
