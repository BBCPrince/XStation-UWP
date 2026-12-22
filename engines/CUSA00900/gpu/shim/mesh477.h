// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include "stream399.h"

namespace Mesh477 {
constexpr size_t Max=14, MaxAll=112;
constexpr size_t target(uint64_t freeMiB,size_t parked,size_t active) {
    // Free already excludes parked storage. Never count a future allocation
    // as extra headroom. Keep a small hysteresis band for completed returns.
    if(active>=MaxAll || parked>Max || freeMiB<320)return 0;
    const size_t limit=std::min(Max,MaxAll-active);
    if(freeMiB<352){
        const size_t trim=(352-freeMiB+7)/8;
        return std::min(limit,parked>trim?parked-trim:0);
    }
    if (freeMiB<368)return std::min(limit,parked);
    return std::min(limit,parked+std::min<size_t>(Max,(freeMiB-360)/8));
}
static_assert(target(440,0,36)==10 && target(360,10,36)==10 && target(340,10,36)==8);
static_assert(target(319,14,0)==0 && target(512,0,111)==1 && target(1000,0,0)==14);
template<typename T>
class Pool {
    using Ptr=std::unique_ptr<T>;
    using List=std::vector<Ptr>;
    using Clock=std::chrono::steady_clock;
    // The draw owner keeps its fast-path stack. This worker touches only
    // unbound resources and finished tickets, never active mesh ranges.
    std::mutex mu;
    std::condition_variable cv;
    std::thread worker;
    List ready;
    XsUpload399::Retired<T> retired;
    std::function<Ptr()> create;
    bool quit{},wake{},request{},inflight{};
    size_t goal{};
    Clock::time_point retry{},deadline{};
    std::atomic<size_t> held{};
    void publish() {
        held.store(ready.size()+retired.size()+size_t(request||inflight),std::memory_order_release);
    }
    void run() {
        std::unique_lock lock{mu};
        for(;;) {
            cv.wait(lock,[&]{return quit||wake;});
            if(quit)return;
            wake=false;
            // Original release/acquire handoff. No callback captures Pool.
            recycled+=retired.Drain(ready,Max);
            while(!ready.empty() && ready.size()+retired.size()>goal) {
                auto old=std::move(ready.back());
                ready.pop_back();
                lock.unlock();
                old.reset();
                lock.lock();
                ++trimmed;publish();
                if(quit)return;
            }
            if(!request)continue;
            request=false;
            if(ready.size()+retired.size()>=goal || Clock::now()>deadline) {publish();continue;}
            inflight=true;
            lock.unlock();
            const auto start=Clock::now();
            auto b=create();
            const auto cost=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();
            lock.lock();
            workerUs+=cost;
            if(!b) {
                ++refused;retry=Clock::now()+std::chrono::milliseconds(250);
            }else if(!quit && ready.size()+retired.size()<goal){
                ready.push_back(std::move(b));++built;
            }else{
                lock.unlock();b.reset();lock.lock();++trimmed;
            }
            inflight=false;
            publish();
        }
    }
public:
    std::atomic<uint64_t> built{},recycled{},trimmed{},refused{},workerUs{},delivered{};
    Pool(){ready.reserve(Max);}
    Pool(const Pool&)=delete;
    ~Pool(){stop();}
    void stop() {
        if(!worker.joinable())return;
        {std::lock_guard lock{mu};quit=true;}
        cv.notify_one();worker.join();
    }
    size_t size()const{return held.load(std::memory_order_acquire);}
    bool started() const {return worker.joinable();}
    void start(std::function<Ptr()> maker) {
        if(worker.joinable())return;
        create=std::move(maker);
        worker=std::thread([this]{run();});
    }
    // One draw owner enqueues tickets. The scheduler only publishes the
    // atomic completion bit, even if the cache has since been destroyed.
    template<typename Defer>
    void retire(Ptr b,Defer defer){
        std::function<void()> signal;
        {
            std::lock_guard lock{mu};
            retired.Retire(std::move(b),[&](auto fn){signal=std::move(fn);});
            publish();
        }
        defer(std::move(signal));
    }
    void service(List& spare,size_t limit,bool allocate) {
        if(!worker.joinable())return;
        std::unique_lock lock{mu,std::try_to_lock};
        if(!lock || quit)return;
        while(spare.size()>limit){
            ready.push_back(std::move(spare.back()));spare.pop_back();
        }
        while(!ready.empty() && spare.size()<limit) {
            spare.push_back(std::move(ready.back()));ready.pop_back();++delivered;
        }
        goal=limit-spare.size();
        const auto t=Clock::now();
        if(request && (ready.size()+retired.size()>=goal || !allocate))request=false;
        if(allocate && !inflight && !request && t>=retry && ready.size()+retired.size()<goal){
            request=true;
            deadline=t+std::chrono::milliseconds(20);
            retry=t+std::chrono::milliseconds(16);
        }
        publish();
        if(!request && !retired.size() && ready.size()<=goal)return;
        wake=true;
        lock.unlock();cv.notify_one();
    }
};
}
