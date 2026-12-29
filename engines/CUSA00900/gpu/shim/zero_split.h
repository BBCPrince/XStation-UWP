// SPDX-License-Identifier: GPL-2.0-or-later
// XStation 2026-12-28: the pieces in which one level of a block-compressed picture is filled from a small buffer
// of zeros. Every piece fits the buffer (padded rows included), the pieces cover the level once.
#pragma once
#include <algorithm>
#include <cstdint>
#include "xs_transfer.h"
namespace XsZero {
struct Piece {
    std::uint32_t y, height, z, depth, layer, layers; // texels, slices, layers
    XsTransfer::Layout layout;
};
template <typename Add>
constexpr bool Split(std::uint32_t width, std::uint32_t height, std::uint32_t depth, std::uint32_t layers,
                     std::uint32_t bytes, std::uint32_t bw, std::uint32_t bh, std::uint64_t room, Add&& add) {
    using U = std::uint32_t;
    if (!width || !height || !depth || !layers || !bytes || !bw || !bh || (depth > 1 && layers > 1)) return false;
    const bool volume = depth > 1;
    const U slices = volume ? depth : layers;
    const auto plan = [&](U rows, U n) { return XsTransfer::Plan(width, rows, volume ? n : 1, volume ? 1 : n, bytes, bw, bh); };
    const auto fits = [&](U rows, U n) { const auto l = plan(rows, n); return l.size && l.size <= room; };
    U step = slices;
    while (step > 1 && !fits(height, step)) step = (step + 1) / 2;
    U part = (height + bh - 1) / bh * bh;
    while (part > bh && !fits(std::min(part, height), step)) part = (part / bh + 1) / 2 * bh;
    if (!fits(std::min(part, height), step)) return false;
    for (U first = 0; first < slices; first += step) {
        const U n = std::min(step, slices - first);
        for (U y = 0; y < height; y += part) {
            const U rows = std::min(part, height - y);
            add(Piece{y, rows, volume ? first : 0, volume ? n : 1, volume ? 0 : first, volume ? 1 : n, plan(rows, n)});
        }
    }
    return true;
}
} // namespace XsZero
