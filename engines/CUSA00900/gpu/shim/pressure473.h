// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace XsPressure473 {
using U=std::uint64_t;
constexpr U MiB=1024*1024, critical=256*MiB, overlapFloor=320*MiB, normal=384*MiB;

inline bool enabled() {
    static const bool value=[]{
        bool on=true;
        if (const char* root=std::getenv("BB_GPU_USER_DIR"); root && *root) {
            const auto path=std::string(root)+"\\stream-pressure.txt";
            if(auto* file=std::fopen(path.c_str(),"rb")) {
                on=std::fgetc(file)!='0';
                std::fclose(file);
            }
        }
        std::printf("XsPressure473 active=%d overlapMiB=320 emergencyMiB=256 maxReuseMiB=8\n",int(on));
        return on;
    }();
    return value;
}
struct Policy {
    U target;
    U lifetimeMs;
    bool drain;
    constexpr bool keep(U held, U now, U stamp) const noexcept {
        return !drain && target && held<=target && (now<stamp || now-stamp<lifetimeMs);
    }
    constexpr bool admit(U held,U incoming) const noexcept {
        return !drain && incoming && incoming<=target && held<=target-incoming;
    }
};
constexpr Policy policy(U room,bool valid,bool adaptive) noexcept {
    if(!valid || room<critical) return {0,0,true};
    if(!adaptive)return {room>=normal?8*MiB:0,2500,false};
    // Same 8 MiB envelope as .472, carved from the existing speculative pool.
    // Shrink in bounded batches, but purge immediately in an emergency.
    if(room>=normal)return {8*MiB,12000,false};
    if(room>=overlapFloor)return {4*MiB,10000,false};
    if(room>=288*MiB)return {2*MiB,6000,false};
    return {0,0,false};
}
constexpr bool paceFirst(U limit,U charged,U room,bool valid) noexcept {
    // Only preserve the already allocated third block during an upload burst.
    // The allocator's exact ring check still excludes dedicated/held resources.
    return valid && limit==32*MiB && charged==48*MiB &&
           room>=overlapFloor && room<512*MiB;
}
}
