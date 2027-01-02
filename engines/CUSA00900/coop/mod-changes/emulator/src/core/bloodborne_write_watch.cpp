// SPDX-License-Identifier: GPL-2.0-or-later
// Changed for XStation between 2026-12-27 and 2027-01-02, see engines/CUSA00900/coop/README.md.
// XStation: no hardware write watch (diagnostics of the mod's authors only).
#include <windows.h>
#include "core/bloodborne_write_watch.h"
namespace Core::Bloodborne {
bool WatchByteWrites(u64, WriteObserver) { return false; }
size_t ReadableBytesAt(u64 address, size_t most) {
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(reinterpret_cast<const void*>(address), &info, sizeof(info)) || info.State != MEM_COMMIT ||
        (info.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return 0;
    const u64 end = reinterpret_cast<u64>(info.BaseAddress) + info.RegionSize;
    return end - address < most ? size_t(end - address) : most;
}
} // namespace Core::Bloodborne
