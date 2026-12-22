// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdlib>
#include <cerrno>
#include <string>
namespace Play366 {
using U=std::uint64_t;
inline thread_local constinit bool post=false;
inline bool conditional=true;
inline std::atomic<bool> playing{false};
inline std::atomic<U> n{},bytes{},output{},ended{},errors{},raws{},wraps{};
inline bool Enabled(){
    const auto* dir=std::getenv("BB_GPU_USER_DIR");
    if(!dir)return false;
    auto* f=std::fopen((std::string(dir)+"\\gpu-draw.txt").c_str(),"rb");
    if(!f)return errno==ENOENT;
    int m=std::fgetc(f);
    std::fclose(f);
    return m=='o'||m=='t'||m=='q';
}
// Continue an already active resource stream through a short dip in draw count.
// Selection occurs only at Init. Never change the decoder of a live stream.
inline std::atomic<bool> grace{false};
inline std::atomic<U> fallback_calls{},fallback_out{},fallback_ticks{},fallback_slowest{},additional{};
inline bool AllowTail(){
    auto* root=std::getenv("BB_GPU_USER_DIR");
    if(!root)return false;
    auto* f=std::fopen((std::string(root)+"\\xs-original450.on").c_str(),"rb");
    if(!f)return errno==ENOENT;
    std::fclose(f);
    return false;
}
inline U Clock(){
    LARGE_INTEGER t;QueryPerformanceCounter(&t);return t.QuadPart;
}
inline void Observe(U bytesOut,U begin){
    const U elapsed=Clock()-begin;
    fallback_calls.fetch_add(1,std::memory_order_relaxed);
    fallback_out.fetch_add(bytesOut,std::memory_order_relaxed);
    fallback_ticks.fetch_add(elapsed,std::memory_order_relaxed);
    U prev=fallback_slowest.load(std::memory_order_relaxed);
    while(prev<elapsed && !fallback_slowest.compare_exchange_weak(prev,elapsed,std::memory_order_relaxed)){}
}
inline bool Choose(bool raw){
    if(raw || !post || !playing.load(std::memory_order_relaxed))return false;
    if(grace.load(std::memory_order_relaxed))additional.fetch_add(1,std::memory_order_relaxed);
    (raw?raws:wraps).fetch_add(1,std::memory_order_relaxed);
    return true;
}
inline void Count(U in,U out,int rc){
    bytes.fetch_add(in,std::memory_order_relaxed);
    output.fetch_add(out,std::memory_order_relaxed);
    if(rc==1)ended.fetch_add(1,std::memory_order_relaxed);
    if(rc<0)errors.fetch_add(1,std::memory_order_relaxed);
    n.fetch_add(1,std::memory_order_release);
}
}
extern "C" void xs_play_role(const char* name) {
    Play366::post=name && (!std::strcmp(name,"Core.Res.PostProcessor_0") ||
                            !std::strcmp(name,"Core.Res.PostProcessor_1"));
}
extern "C" void xs_play_tick(unsigned group,unsigned draws,int on,int report) {
    using namespace Play366;
    static const bool allow_tail=AllowTail();
    static unsigned left=0;
    const bool dense=on && draws>8000;
    const bool tail=allow_tail && !dense && on && draws>=4800 && left;
    left=dense?5:tail?left-1:0;
    grace.store(tail,std::memory_order_relaxed);
    playing.store(dense || tail,std::memory_order_relaxed);
    if(report){
        const auto take=[](auto& v){return (unsigned long long)v.exchange(0,std::memory_order_relaxed);};
        const auto nc=take(fallback_calls),extra=take(additional);
        if(nc || extra || group%128==0){
           LARGE_INTEGER freq;QueryPerformanceFrequency(&freq);
           std::printf("XsDecode450 tick=%llu group=%u draws=%u grace=%d enabled=%d extra=%llu fallback=%llu bytes=%llu us=%llu slowest=%llu\n",
                 (unsigned long long)GetTickCount64(),group,draws,int(tail),int(allow_tail),extra,nc,take(fallback_out),
                 take(fallback_ticks)*1000000ull/freq.QuadPart,take(fallback_slowest)*1000000ull/freq.QuadPart);
        }
    }
    if(!report)return;
    static U prior=0;
    const U current=n.load(std::memory_order_acquire);
    if(current==prior)return;
    prior=current;
    auto get=[](auto& x){return (unsigned long long)x.load(std::memory_order_relaxed);};
    std::printf("XsPack group=%u calls=%llu raw=%llu wrap=%llu in=%llu out=%llu done=%llu err=%llu\n",
                group,get(n),get(raws),get(wraps),get(bytes),get(output),get(ended),get(errors));
}
