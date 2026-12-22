// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <string>

namespace First480 {
using U=std::uint64_t;
// A GPU image's monotonic UID never follows the physical allocation into
// another lifetime. No queue waits, mutable pointers or unbounded history.
// A busy slot means the new allocation retains its original clear.
constexpr U pending=1,claimed=2,covered=3,slots=1024;
inline std::array<std::atomic<U>,slots> states{};
static_assert(std::atomic<U>::is_always_lock_free);
inline std::atomic<U> armed{},saved{},kept{},collisions{};
#ifdef FIRST480_TEST
inline std::atomic<bool> testOn{true};
#endif
inline bool enabled(){
#ifdef FIRST480_TEST
    return testOn.load(std::memory_order_relaxed);
#else
    static const bool on=[]{
        bool allow=true;
        if(auto* p=std::getenv("BB_GPU_USER_DIR");p&&*p){
            const auto path=std::string(p)+"\\texture-first-write.txt";
            if(auto* f=std::fopen(path.c_str(),"rb")){
                allow=std::fgetc(f)!='0';
                std::fclose(f);
            }
        }
        std::printf("XsFirst480 active=%u slots=1024\n",unsigned(allow));
        return allow;
    }();
    return on;
#endif
}
inline bool change(U id,U from,U to){
    U expected=from?((id<<2)|from):0;
    return states[id%slots].compare_exchange_strong(expected,to?((id<<2)|to):0,
                                                  std::memory_order_acq_rel,std::memory_order_acquire);
}
inline U arm(U id){
    if(!id || id>(~U(0)>>2) || !enabled())return 0;
    if(!change(id,0,pending)){collisions.fetch_add(1,std::memory_order_relaxed);return 0;}
    armed.fetch_add(1,std::memory_order_relaxed);
    return id;
}
inline bool available(U id){
    return id && id<=(~U(0)>>2) && states[id%slots].load(std::memory_order_acquire)==((id<<2)|pending);
}
// Every earlier barrier or an abandoned image invalidates an unclaimed ticket.
inline void use(U id){if(available(id))change(id,pending,0);}
inline bool claim(U id){return available(id) && change(id,pending,claimed);}
inline bool commit(U id){return id && change(id,claimed,covered);}
// Recorder may arrive at any point. Only a full overwrite already recorded
// into the ordered stream permits omission. All original barriers stay.
inline bool omit(U id){
    if(!id)return false;
    if(!change(id,pending,0) && !change(id,claimed,0) && change(id,covered,0)){
        saved.fetch_add(1,std::memory_order_relaxed);return true;
    }
    kept.fetch_add(1,std::memory_order_relaxed);return false;
}
template<class Regions>
inline bool full(const Regions& copies,U width,U height,U levels,U blockBytes,U inputBytes){
    if(!width || !height || width>256 || height>256 || levels<1 || levels>9 ||
       (blockBytes!=8 && blockBytes!=16) || levels!=copies.size())return false;
    U index=0;
    for(const auto& r:copies){
        const auto& sub=r.imageSubresource;
        if(sub.mipLevel!=index++ || sub.baseArrayLayer || sub.layerCount!=1 ||
           static_cast<unsigned>(sub.aspectMask)!=1u || r.imageOffset.x || r.imageOffset.y ||
           r.imageOffset.z || r.imageExtent.width!=width || r.imageExtent.height!=height ||
           r.imageExtent.depth!=1 || r.bufferOffset%blockBytes || r.bufferOffset>inputBytes ||
           (r.bufferRowLength && (r.bufferRowLength<width || r.bufferRowLength%4)) ||
           (r.bufferImageHeight && (r.bufferImageHeight<height || r.bufferImageHeight%4)))return false;
        const U pitch=r.bufferRowLength?r.bufferRowLength:width;
        const U bytes=(((height-1)/4)*((pitch+3)/4)+(width+3)/4)*blockBytes;
        if(bytes>inputBytes-r.bufferOffset)return false;
        if(width>1)width/=2;
        if(height>1)height/=2;
    }
    return true;
}
}
