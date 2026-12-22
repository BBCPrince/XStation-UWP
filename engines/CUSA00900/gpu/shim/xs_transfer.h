// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>

namespace XsTransfer {
// Only use for buffers whose storage layout we control. The GPU copies
// the original extent. Pitch is in bytes, Vulkan row/height in texels.
struct Layout {
    std::uint32_t row, height;
    std::uint64_t size;
};
constexpr Layout Plan(std::uint32_t width, std::uint32_t height,
                      std::uint32_t depth, std::uint32_t layers,
                      std::uint32_t bytes, std::uint32_t bw=1, std::uint32_t bh=1) {
    using U = std::uint64_t;
    if (!width || !height || !depth || !layers || !bw || !bh || !bytes || 256 % bytes)
        return {};
    const U pitch = (((U(width)+bw-1)/bw)*bytes + 255) & ~U(255);
    U rows = (U(height)+bh-1)/bh;
    if ((layers>1 || depth>1) && (pitch & 511)) rows += rows & 1;
    const U slices = U(depth)*layers;
    if (pitch/bytes*bw>UINT32_MAX || rows*bh>UINT32_MAX ||
        (UINT64_MAX-511)/slices/rows < pitch) return {};
    return {std::uint32_t(pitch/bytes*bw), std::uint32_t(rows*bh),
            (pitch*rows*slices+511)&~U(511)};
}
static_assert(Plan(480,270,1,1,4).row==512);
static_assert(Plan(480,270,1,1,4).size==552960);
static_assert(Plan(17,9,1,6,8,4,4).size==6144);
}
