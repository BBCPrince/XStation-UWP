// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>
namespace Crowd {
// Use the maximum in the actual retained index snapshot, inclusive of
// baseVertex and treating restart indices as ordinary references. The
// old span remains an upper bound. Attribute offset must be zero, rate
// per vertex and native and guest strides equal on entry.
inline uint32_t TrimVertex(uint32_t prior,uint32_t stride,uint64_t last,bool eligible) noexcept {
    constexpr uint32_t minimum = 16384+256;
    if(!eligible || !stride || prior<=minimum || last>=prior/stride)return prior;
    uint64_t bound=(last+1)*stride+16; // one full stride plus the legacy format guard
    if(bound>=prior)return prior;
    return bound<minimum?minimum:(uint32_t)bound;
}
}
