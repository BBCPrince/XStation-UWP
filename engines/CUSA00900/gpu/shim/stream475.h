// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
namespace Stream475 {
using U=std::uint64_t;
constexpr U MiB=1048576;
struct Plan { unsigned limit,images,us; U bytes; };
inline std::atomic<unsigned> priorUs{0};
constexpr Plan plan(U room,U used,bool valid,bool reuse,unsigned dt) {
    if(!valid || !used || room<352*MiB || dt>21000)return {};
    if(room>=512*MiB && used<=4600*MiB)
        return {3,reuse?256u:384u,310,(reuse?16u:24u)*MiB};
    if(room>=416*MiB)return {2,192,230,12*MiB};
    if(room>=384*MiB)return {2,128,175,8*MiB};
    return {1,64,120,4*MiB};
}
}
