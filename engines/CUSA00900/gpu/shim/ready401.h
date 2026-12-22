// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
namespace XsReady401 {
// Keep at most the existing 14 x 8 MiB. Count spare bytes once, since
// they already count against app memory. Drop slots before new commitments
// can eat into the margin. Avoid allocation and release oscillation.
constexpr unsigned Target(uint64_t freeMiB, uint64_t parked) noexcept {
    if(freeMiB<480 || parked>14)return 0;
    const uint64_t room=freeMiB+8*parked;
    if(room<=560)return 0;
    return room>=672?14:unsigned((room-560)/8);
}
constexpr bool Refill(uint64_t freeMiB, uint64_t parked) noexcept {
    return freeMiB>=608 && parked<Target(freeMiB,parked);
}
inline constexpr unsigned long long Bytes=8u<<20;
inline constexpr char Label[]="Read-only mesh uploads";
}
