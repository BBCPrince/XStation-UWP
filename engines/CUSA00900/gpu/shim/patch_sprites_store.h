// SPDX-License-Identifier: GPL-2.0-or-later
// 2026-12-26: see patch_sprites.h. The hull and domain shaders' code by module, and the geometry shaders made of them.
#pragma once
#include <cstdint>
#include <span>
#include <vector>
namespace PatchSprites {
bool Enabled(); // XS_PATCH_SPRITES=0 leaves the draws out, as before
void Keep(std::uint64_t module, std::span<const std::uint32_t> code);
bool Usable(std::uint64_t hull, std::uint64_t domain, std::uint32_t points, std::uint64_t hull_hash, std::uint64_t domain_hash);
std::vector<std::uint32_t> Geometry(std::uint64_t hull, std::uint64_t domain);
}
