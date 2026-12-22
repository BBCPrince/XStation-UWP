// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <array>
// One clock for game, processor, recording, cache and display threads.
// Completed spans, no pointers or command data. The current log flusher is
// the only file writer. Never block a producer on a full ring or a writer.
namespace Route478 {
using U=std::uint64_t;
using D=std::uint32_t;
enum Kind : D {
    Frame=1, WaitLock, Idle, Commands, EndFrame, Flush, Drain, Signals, Retire,
    GfxPrepare, PublishGraphics, PublishCompute, SubmitLock, WaitPermit, SubmitAPI,
    PermitReset, NotifyDone, QueueWait, WaitLabel, PrepareFlip, Flip, Recording,
    Chunk, Cache, HeapCall, HeapOptimise, Headroom, Task, Doorbell, Limit, TraceIO, Vblank,
    Note=98, Loss=99
};
struct Span {U end;D us,thread,kind,detail;};
static_assert(sizeof(Span)==24 && std::atomic<U>::is_always_lock_free);
constexpr D Capacity=32768;
constexpr U MaxBytes=24ull*1024*1024;
struct Slot { Span span; std::atomic<bool> ready{}; };
inline std::array<Slot,Capacity> ring{};
alignas(64) inline std::atomic<U> put{},missed{};
alignas(64) inline std::atomic<U> taken{}, outstanding{};
inline std::atomic<D> ids{};
inline std::atomic<bool> enabled{};
inline D id(){
    static thread_local const D n=ids.fetch_add(1,std::memory_order_relaxed)+1;
    return n;
}
inline U us(){
    return (U)std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline void log(Kind k,U a,U b,D value=0,D minUs=0){
    if(b<a || b-a<minUs || !enabled.load(std::memory_order_relaxed))return;
    // Reserve capacity before a position. A preempted producer can delay
    // consumption, but no other producer spins or leaves a hole on overflow.
    if(outstanding.fetch_add(1,std::memory_order_acq_rel)>=Capacity){
        outstanding.fetch_sub(1,std::memory_order_release);
        missed.fetch_add(1,std::memory_order_relaxed);
        return;
    }
    const auto i=put.fetch_add(1,std::memory_order_relaxed);
    auto& slot=ring[i%Capacity];
    slot.span={b,D(b-a>0xffffffffu?0xffffffffu:b-a),id(),D(k),value};
    slot.ready.store(true,std::memory_order_release);
}
inline void mark(Kind k,D v=0){const U t=us();log(k,t,t,v);}
inline void elapsed(Kind k,U start,D v=0,D minUs=0){log(k,start,us(),v,minUs);}
struct Scope {
    Kind k; D info,threshold; U start;
    Scope(Kind type,D v=0,D limit=0):k(type),info(v),threshold(limit),start(us()){}
    ~Scope(){elapsed(k,start,info,threshold);}
};
#ifdef ROUTE478_OWNER
static FILE* stream478;
static U bytes478=0;
static std::array<Span,2048> batch478;
extern "C" void xs478_init(const char* local){
    char name[32768];
    const int n=std::snprintf(name,sizeof(name),"%s\\cpu-route478.bin",local);
    if(n<=0 || n>=int(sizeof(name)))return;
    stream478=std::fopen(name,"wb");
    if(!stream478){std::puts("XsTrace478 file unavailable");return;}
    enabled.store(true,std::memory_order_release);
    mark(Note,479);
    std::puts("XsRead479 enabled=1 window=524288 bounded=64 format=1");
    std::puts("XsTrace478 active=1 format=24 capMiB=24");
}
extern "C" void xs478_drain(){
    if(!stream478)return;
    const auto begin=us();
    const U stop=put.load(std::memory_order_acquire);
    U at=taken.load(std::memory_order_relaxed);
    const auto lost=missed.exchange(0,std::memory_order_relaxed);
    if(lost)std::printf("XsTrace478 lost=%llu\n",(unsigned long long)lost);
    bool failed=false;
    while(at<stop){
        size_t n=0;
        while(at<stop && n<batch478.size()){
            auto& slot=ring[at%Capacity];
            if(!slot.ready.load(std::memory_order_acquire))break;
            batch478[n++]=slot.span;
            slot.ready.store(false,std::memory_order_relaxed);
            ++at;
        }
        if(!n)break;
        taken.store(at,std::memory_order_release);
        outstanding.fetch_sub(n,std::memory_order_release);
        size_t keep=0;
        for(size_t i=0;i<n;++i){
            const auto& e=batch478[i];
            if(e.us<150 && (e.kind==PublishGraphics || e.kind==SubmitAPI || e.kind==PermitReset ||
                e.kind==NotifyDone || e.kind==Task || e.kind==Chunk))continue;
            batch478[keep++]=e;
        }
        n=keep;
        if(!n)continue;
        if(bytes478+sizeof(Span)*n>MaxBytes || std::fwrite(batch478.data(),sizeof(Span),n,stream478)!=n){
            failed=true;break;
        }
        bytes478+=sizeof(Span)*n;
    }
    if(failed || std::fflush(stream478)){
        enabled.store(false,std::memory_order_release);
        std::fclose(stream478);stream478=nullptr;
        std::printf("XsTrace478 stopped bytes=%llu\n",(unsigned long long)bytes478);
        return;
    }
    if(lost)mark(Loss,D(lost));
    elapsed(TraceIO,begin,D(bytes478));
}
#endif
}
