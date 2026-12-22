#include "fast394.h"
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
#include <cstring>
#include <thread>
#include <x86intrin.h>
namespace XsAssist {
// Only offer plain memory moves. No allocation, guest calls, waits or
// lock acquisition on the helper side. The owner must join before releasing
// its mapping lock. When the other thread is busy the owner takes both halves.
struct alignas(128) Copy {
    enum State:unsigned {Free,Filling,Offered,Taken,Done};
    std::atomic<unsigned> phase{Free};
    unsigned char* dst;
    const unsigned char* src;
    size_t len;
    bool Help()noexcept{
        unsigned expected=Offered;
        if(phase.load(std::memory_order_relaxed)!=Offered ||
           !phase.compare_exchange_strong(expected,Taken,std::memory_order_acquire))return false;
        XsStream::Transfer(dst,src,len);
        _mm_sfence();  // a Vulkan stream allocation may use write combining
        phase.store(Done,std::memory_order_release);
        return true;
    }
    size_t Move(unsigned char* d,const unsigned char* s,size_t n)noexcept {
        unsigned expected=Free;
        if(n<65536 || !phase.compare_exchange_strong(expected,Filling,std::memory_order_acquire)){
            XsStream::Transfer(d,s,n);
            return 0;
        }
        // Cache-line separation keeps the two copies disjoint on the bus.
        const size_t bytes=((uintptr_t(d)+n/2+63)&~uintptr_t(63))-uintptr_t(d);
        src=s+bytes;dst=d+bytes;len=n-bytes;
        phase.store(Offered,std::memory_order_release);
        XsStream::Transfer(d,s,bytes);
        expected=Offered;
        if(phase.compare_exchange_strong(expected,Filling,std::memory_order_acq_rel)){
            XsStream::Transfer(d+bytes,s+bytes,n-bytes);
            phase.store(Free,std::memory_order_release);
            return 0;
        }
        unsigned spins=0;
        while(phase.load(std::memory_order_acquire)!=Done){
            if(++spins<4096)_mm_pause();
            else std::this_thread::yield();
        }
        phase.store(Free,std::memory_order_release);
        return n-bytes;
    }
};
inline Copy job;
template<class Pipe> inline void Drain(Pipe& pipe,unsigned reason){
    if(pipe.Idle())return;
    ++pipe.drains;
    const auto i=reason<Pipe::NumReasons?reason:unsigned(Pipe::ReasonRasterizer);
    ++pipe.drains_by_reason[i];
    const auto start=__rdtsc();
    unsigned spins=0;
    while(!pipe.Idle()){
        if(job.Help())spins=0;
        else if(++spins<4096)_mm_pause();
        else std::this_thread::yield();
    }
    const auto cycles=__rdtsc()-start;
    pipe.drain_cycles+=cycles;
    pipe.cycles_by_reason[i]+=cycles;
}
}
