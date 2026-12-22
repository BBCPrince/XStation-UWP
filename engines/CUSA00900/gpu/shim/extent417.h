// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
namespace XsExtent417 {
// The index limit on a draw can select a shorter prefix of a static stream.
// A few layouts instead ask for one trailing vertex. Never read extra guest
// bytes in the speculative pass. Only reserve room in the host slab.
inline constexpr unsigned pad=96;
constexpr unsigned Space(unsigned bytes,unsigned index,bool rolling) {
    return bytes+(rolling && !index ? pad:0);
}
constexpr bool Prefix(unsigned stored,unsigned requested,unsigned streamWidth,
                      unsigned drawWidth,bool rolling) {
    return streamWidth==drawWidth && (stored==requested ||
        (rolling && !drawWidth && requested>0 && requested<stored));
}
constexpr bool Extend(unsigned stored,unsigned requested,unsigned streamWidth,
                      unsigned drawWidth,bool rolling,bool speculative,bool prepare) {
    return rolling && speculative && !prepare && !streamWidth && !drawWidth &&
        stored && requested>stored && requested-stored<=pad;
}
}
