// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>

namespace XsTail {
using U=std::uint64_t;
constexpr U KiB=1024, MiB=1024*KiB;
// Immutable stream buffers have a 256-byte aligned high water mark.
// Only the unissued suffix is eligible, even when earlier items expire.
// Packing a new upload must not revive a slab that is about to retire.
inline bool Fits(U now,U born,U used,U tail,U bytes,U capacity,U lease) {
    if(!bytes || lease || !tail || tail>capacity || (tail&255u) ||
       (capacity&255u) || bytes>capacity-tail || now<born || now<used)return false;
    if(now-born<=185)return true;
    // Stay within the ordinary area streaming horizon. A matched slab has
    // already been active this frame or in the previous few frames.
    return now-born<=2400 && now-used<=120 && (bytes>=16*KiB || capacity-tail<=MiB);
}
}
