// SPDX-License-Identifier: GPL-2.0-or-later
// XStation (2026-12-27): what our loader still calls and the mod's network part no longer has.
#include <cstdint>
extern "C" void bbnet_set_image(unsigned char*, std::uint64_t) {}   // The Hunter's Dream pool: not in the mod
extern "C" void bbnet_initialize(void) {}                           // the mod's session starts with the game's own calls
