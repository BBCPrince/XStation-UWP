// SPDX-License-Identifier: GPL-2.0-or-later
// Changed for XStation between 2026-12-27 and 2027-01-02, see engines/CUSA00900/coop/README.md.
// XStation: our own crash report stays the only one (an Xbox app has no minidumps).
#include <windows.h>
#include "core/bloodborne_crash_dump.h"
namespace Core::Bloodborne {
void InstallCrashCatcher(u64, u64) {}
void LowerThisThreadPriority() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); }
void WriteCrashReport(void*) {}
void WriteFreezeReport(u32, s64) {}
void NoteGameThreadTick() {}
void ReportFreezeOnClose() {}
} // namespace Core::Bloodborne
