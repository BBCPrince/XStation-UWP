// Ports 2026-12-08 (Bloodborne-Ports-20261208): the switches of the ported fixes (bb_port_fixes.h).
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <windows.h>
#include "bb_port_fixes.h"

extern "C" const char* runtime_file_user_dir(void);

namespace BbPortFixes {
namespace {
const char* const kNames[Count] = {"gcn_float",  "nan_guard", "vertex_zero",   "clear_layer",
                                   "dispatch_check", "motion_cache", "log_buffer", "file_lock",
                                   "thread_handles", "load_speed", "respawn",   "gpu_wait",
                                   "zpass_order", "fast_inflate", "app_budget"};
std::atomic<uint32_t> g_bits{0};
std::atomic<uint32_t> g_load_parts{128};
std::once_flag g_once;

void Load() {
    // zpass_order is off unless asked for (it froze the game on the Xbox, PORTS-20261208.md "Results"); fast_inflate
    // too (the first load took ~11 s instead of ~6 s with it, and the user wants no load change that risks stability).
    uint32_t bits = ((1u << Count) - 1u) & ~(1u << ZpassOrderBit) & ~(1u << FastInflateBit) & ~(1u << GcnFloatBit) & ~(1u << VertexZeroBit); // Default to the app budget with both shader overrides disabled.
    // The user folder is set from the command line (probe.c runtime_file_configure) before anything asks.
    char path[1100];
    std::snprintf(path, sizeof(path), "%s\\port-fixes.txt", runtime_file_user_dir());
    char text[1024] = {};
    if (FILE* f = std::fopen(path, "rb")) {
        const size_t n = std::fread(text, 1, sizeof(text) - 1, f);
        std::fclose(f);
        text[n] = 0;
    }
    for (char* p = text; *p; ++p) {
        if (*p == '\r' || *p == '\n' || *p == ',' || *p == '\t') {
            *p = ' ';
        }
    }
    for (unsigned i = 0; i < Count; ++i) {
        const size_t k = std::strlen(kNames[i]);
        for (const char* p = text; (p = std::strstr(p, kNames[i])); p += k) {
            if ((p == text || (unsigned char)p[-1] <= ' ') && p[k] == '=') {
                if (std::atoi(p + k + 1) == 0) {
                    bits &= ~(1u << i);
                } else {
                    bits |= 1u << i;
                }
            }
        }
    }
    for (const char* p = text; (p = std::strstr(p, "load_parts=")); p += 11) {
        if (p == text || (unsigned char)p[-1] <= ' ') {
            const long v = std::atol(p + 11);
            g_load_parts.store(v < 21 ? 21u : v > 4096 ? 4096u : static_cast<uint32_t>(v), std::memory_order_relaxed);
        }
    }
    g_bits.store(bits, std::memory_order_release);
    std::fprintf(stderr, "Port fixes (2026-12-08): ");
    for (unsigned i = 0; i < Count; ++i) {
        std::fprintf(stderr, "%s=%u ", kNames[i], (bits >> i) & 1u);
    }
    std::fprintf(stderr, "load_parts=%u\n", g_load_parts.load(std::memory_order_relaxed));
    std::fflush(stderr);
}
} // namespace

uint32_t Bits() {
    std::call_once(g_once, Load);
    return g_bits.load(std::memory_order_acquire);
}

uint32_t LoadParts() {
    Bits();
    return g_load_parts.load(std::memory_order_relaxed);
}
} // namespace BbPortFixes

extern "C" int bb_port_fix_on(unsigned bit) {
    return BbPortFixes::On(static_cast<BbPortFixes::Bit>(bit)) ? 1 : 0;
}
