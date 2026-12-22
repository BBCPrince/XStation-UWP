#pragma once
// audit 2026-12-05 (Bloodborne-Audit-20261205/audit_cache.py): the shader cache id without the driver file's time.
#include <array>
#include <cstdint>
#include "bb_port_fixes.h" // ports 2026-12-08
namespace BbCacheId {
// Bump when the shader recompiler, the SPIR-V it makes or the cache format changes.
inline constexpr uint32_t Generation = 2; // ports 2026-12-08: GCN float rules, NaN guard, vertex inputs
inline std::array<uint8_t, 16> Make(uint32_t vendor, uint32_t device, uint32_t driver_version, uint32_t driver_id,
                                    uint32_t profile_size, uint32_t key_version) {
    uint64_t a = 1469598103934665603ull, b = 0x9E3779B97F4A7C15ull;
    const uint32_t parts[] = {0x42424944u, Generation, vendor, device, driver_version, driver_id, profile_size, key_version,
                             BbPortFixes::ShaderBits()};
    for (const uint32_t p : parts) {
        for (int i = 0; i < 4; ++i) {
            const uint8_t c = uint8_t(p >> (8 * i));
            a = (a ^ c) * 1099511628211ull;
            b = (b ^ c) * 0x100000001B3ull + 0x632BE59BD9B4E019ull;
        }
    }
    std::array<uint8_t, 16> id{};
    for (int i = 0; i < 8; ++i) {
        id[i] = uint8_t(a >> (8 * i));
        id[8 + i] = uint8_t(b >> (8 * i));
    }
    return id;
}
} // namespace BbCacheId
#define BB_CACHE_ID(instance, profile_size)                                                                  \
    BbCacheId::Make((instance).GetVendorID(), (instance).GetDeviceID(), (instance).GetDriverVersion(),         \
                    uint32_t((instance).GetDriverID()), uint32_t(profile_size), 9u)
