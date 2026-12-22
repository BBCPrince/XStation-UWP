// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
namespace XsSpan {
// A non-indexed draw binds its first vertex directly and there are no index
// reads. Retain everything through the last vertex including the entire stride
// and a format guard. Never assume that an indirect/indexed count is a bound.
inline std::uint64_t Linear(std::uint64_t bytes, std::uint32_t stride, std::uint32_t begin,
                            std::uint32_t count, bool direct) {
    using N=std::uint64_t;
    if(!direct || !stride || !count || bytes < (256u<<10) || bytes>UINT32_MAX)return bytes;
    const N records=N(begin)+count;
    if(records>UINT32_MAX || records>bytes/stride)return bytes;
    return std::min<N>(bytes,std::max<N>(256,records*stride+16));
}
}
