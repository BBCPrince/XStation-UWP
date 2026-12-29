// SPDX-License-Identifier: GPL-2.0-or-later
// 2026-12-26: memory for the shader table walkers (flatten_extended_userdata_pass.cpp): reserved once, committed as
// code arrives, with the same protection call Xbyak makes for a buffer of its own.
#include <windows.h>
#include <cstdint>
#include <cstdio>
extern "C" uint64_t runtime_memory_make_room(uint64_t bytes);
extern "C" unsigned char* xs525_code_reserve(size_t bytes) {
    return static_cast<unsigned char*>(VirtualAlloc(nullptr, bytes, MEM_RESERVE, PAGE_READWRITE));
}
extern "C" size_t xs525_code_commit(unsigned char* base, size_t have, size_t want, size_t limit) {
    constexpr size_t step = 256 * 1024;
    want = (want + step - 1) / step * step;
    if (want > limit) want = limit;
    if (!base || want <= have) return have;
    for (int attempt = 0;; ++attempt) {
        if (VirtualAlloc(base + have, want - have, MEM_COMMIT, PAGE_READWRITE)) break;
        if (attempt >= 8) {
            std::fprintf(stderr, "Shader helpers: no memory for %zu KiB (error %lu)\n", (want - have) >> 10, GetLastError());
            std::fflush(stderr);
            return have;
        }
        if (!runtime_memory_make_room(uint64_t(16) << 20)) Sleep(5);
    }
    DWORD old = 0;
    if (!VirtualProtect(base + have, want - have, PAGE_EXECUTE_READWRITE, &old)) {
        std::fprintf(stderr, "Shader helpers: protection refused (error %lu)\n", GetLastError());
        std::fflush(stderr);
        return have;
    }
    std::printf("XsCode525 KiB=%zu\n", want >> 10);
    return want;
}
