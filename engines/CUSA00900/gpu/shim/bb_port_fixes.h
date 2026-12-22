#pragma once
// Ports 2026-12-08 (Bloodborne-Ports-20261208): fixes taken from newer Bloodborne PC ports (Supermedo
// bloodborne_pc 1.9.8.x, visy bloodborne_pc_windows_port 0.8.x). Every fix but zpass_order and fast_inflate is on;
// game-user\port-fixes.txt with words "name=0" / "name=1" turns one off / on (e.g. "gcn_float=0 clear_layer=0"). The start log prints the set.
#include <cstdint>

namespace BbPortFixes {
enum Bit : unsigned {
    GcnFloatBit = 0,      // PS4 float rules for NaN/infinity in translated shaders (Supermedo BB_GCN_FLOAT)
    NanGuardBit = 1,      // float render targets store no NaN/infinity (Supermedo BB_NAN_GUARD)
    VertexZeroBit = 2,    // vertex inputs with no data read as zero; shader reuse needs the same bindings
    ClearLayerBit = 3,    // layered clears one layer at a time (visy BB_CLEAR_LAYER, shadow cubes)
    DispatchCheckBit = 4, // indirect dispatches with impossible sizes are skipped (Supermedo 1.9.8.7)
    MotionCacheBit = 5,   // motion-vector shaders kept, not rebuilt on every world entry (Supermedo 1.9.8.9)
    LogBufferBit = 6,     // log lines written by a background thread (visy 0.7.9)
    FileLockBit = 7,      // per-file offset lock (visy 0.8.2)
    ThreadHandleBit = 8,  // thread handles closed when threads end (visy 0.8.1)
    LoadSpeedBit = 9,     // more map parts per frame on the loading screen (visy 0.8.1): load_parts=N (default 128;
                          // visy's 4096 put VRAM ~700 MiB over the texture budget after loads, 5-10 FPS, 3 of 4 runs)
    RespawnBit = 10,      // faster respawn (visy 0.8.1)
    GpuWaitBit = 11,      // WAIT_REG_MEM that no value can pass is skipped (visy 0.8.1 BB_WAIT_NEVER_PASS)
    ZpassOrderBit = 12,   // occlusion results written in command order (visy BB_ZPASS_IN_ORDER); OFF by default:
                          // each write waits for all host copies, which stalled recording after loads on the Xbox
                          // (0.1.4.127/128: host-copy waits 3 s per 5 s, 10 FPS, the GPU thread stuck for minutes)
    FastInflateBit = 13,  // zlib-ng behind the game's zlib 1.2.3 inflate (visy 0.8.1 BB_FAST_INFLATE)
    AppBudgetBit = 14,    // 2026-12-10 (ports_texture.py): texture eviction by the whole app's memory, GPU marks raised
                          // while the app has room; OFF by default until tested on the Xbox
    Count = 15,
};
// Shader translation depends on these: they are part of the shader cache id.
inline constexpr uint32_t ShaderMask = (1u << GcnFloatBit) | (1u << NanGuardBit) | (1u << VertexZeroBit);

uint32_t Bits(); // loads game-user\port-fixes.txt on first use
uint32_t LoadParts(); // map parts per frame on the loading screen (load_parts=N, 21-4096, default 128)
inline bool On(Bit bit) {
    return (Bits() >> bit) & 1u;
}
inline uint32_t ShaderBits() {
    return Bits() & ShaderMask;
}
inline bool GcnFloat() {
    return On(GcnFloatBit);
}
inline bool NanGuard() {
    return On(NanGuardBit);
}
inline bool VertexZero() {
    return On(VertexZeroBit);
}
} // namespace BbPortFixes

extern "C" int bb_port_fix_on(unsigned bit);
