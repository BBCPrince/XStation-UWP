// XStation (2026-11-28): Bloodborne's "lite" texture pack, made on the console from the player's own game files
// (C++ port of tools/bb_lite.py; nothing from the game is shipped with XStation).
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <string>

// Every single (not cube/array) block-compressed texture in dvdroot_ps4\{chr,parts,obj,map} of <gameFolder>\GameData109
// loses its two largest mip levels (1/4 width and height, never below 64 pixels; the smaller levels stay). Changed files
// go to <gameFolder>\GameData109-lite\dvdroot_ps4 at the same relative path; the originals are never touched. The
// engine reads a file from the -lite folder first when it is there (lite_overlay.py). The folder is made under
// GameData109-lite.xstation-part and renamed when complete, so the engine never sees half a pack. Writes
// <gameFolder>\xstation-bloodborne-lite.txt ("made N" or "tried"). `progress` gets 0..1000 (bytes read so far).
// Returns the number of files written, -1 on failure (the part folder is removed then).
int BloodborneMakeLitePack(const std::wstring& gameFolder, std::string& detail,
                           const std::function<void(int)>& progress = nullptr, unsigned threads = 0);

// Same work between any two dvdroot_ps4 folders (the PC test, tools/pkgtest bblitetest).
int BloodborneLiteFolder(const std::wstring& srcRoot, const std::wstring& dstRoot, std::string& detail,
                         const std::function<void(int)>& progress = nullptr, unsigned threads = 0);

// True when a prepared Bloodborne has no lite pack and wasn't tried yet. A GameData109-lite folder made by hand
// counts as made (the marker is written then).
bool BloodborneLiteNeeded(const std::wstring& gameFolder);
