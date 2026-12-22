// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
namespace XsClear {
// A formatted compute fill is typed. The first range hit can be a complete
// alias of *another* render target (e.g. R32_FLOAT vs RGBA8_UNORM). Prefer
// the matching live backing over interpreting the clear as one channel.
// Never redirect a layer, a partial overlap or a downscaled/host-only view.
template<class Cache, class Id, class Format>
inline Id Select(Cache& cache, Id initial, std::uint64_t address, std::size_t bytes,
                 Format format, unsigned bits) {
    if (!initial || !bytes || !bits || format==Format{}) return initial;
    const auto eligible = [&](const auto& image) {
        const auto& info=image.info;
        return info.guest_address==address && info.guest_size==bytes &&
            info.pixel_format==format && info.num_bits==bits &&
            !info.props.is_depth && !image.usage.host_skip;
    };
    if (eligible(cache.GetImage(initial))) return initial;
    Id best{};
    std::uint64_t last=0,uid=0;
    cache.ForEachImageInRegion(address,bytes,[&](Id id,auto& image) {
        if (!eligible(image)) return;
        if (!best || image.tick_accessed_last>last ||
            (image.tick_accessed_last==last && image.image_uid>uid)) {
            last=image.tick_accessed_last;
            uid=image.image_uid;
            best=id;
        }
    });
    // Keep the ordinary layer and raw/typeless handling if there is no typed
    // full-size match. The caller still validates the range and bit width.
    return best?best:initial;
}
}
