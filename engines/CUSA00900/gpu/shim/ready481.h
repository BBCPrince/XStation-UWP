// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <memory>
#include <mutex>
#include <semaphore>
#include <string>
#include <utility>

// Only the renderer that owns the cache may inspect the page, resolve the
// mapping, or change its protection. Guest threads publish scalar requests.
// The ordinary command remains queued as a guaranteed, ordered fallback.
namespace Ready481 {
using U=std::uint64_t;
constexpr U Page=4096, Slots=1024;
inline U now(){
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
enum class Result { Pending, Declined, Delivered };
#ifdef FIRST481_TEST
inline std::atomic<bool> testOn{true};
inline std::atomic<U> testTime{};
#endif
inline bool enabled(){
#ifdef FIRST481_TEST
    return testOn.load(std::memory_order_relaxed);
#else
    static const bool on=[]{
        bool value=true;
        if(auto* p=std::getenv("BB_GPU_USER_DIR");p&&*p){
            const auto name=std::string(p)+"\\ready-word.txt";
            if(auto* f=std::fopen(name.c_str(),"rb")){
                value=std::fgetc(f)!='0';std::fclose(f);
            }
        }
        std::printf("XsReady481 active=%u page=4096 result=4\n",unsigned(value));
        return value;
    }();
    return on;
#endif
}
inline U page(U a){return a&~(Page-1);}
inline bool onePage(U a,U n){
    return a>=Page && a<(U(1)<<40) && n && n<=Page-(a&(Page-1));
}
struct Request {
    const void* owner;
    U address,bytes,epoch,start,serial{},nextCheck{};
    bool write;
    std::binary_semaphore done{0};
    Request(const void* p,U a,U n,bool w,U e):owner(p),address(a),bytes(n),epoch(e),start(now()),write(w){}
};
struct Word {
    U start{},end{},count{};
    void add(U a,U z){if(a<z){start=a;end=z;++count;}}
    bool exact(U base)const{
        return count==1 && start>=base && start-base<=Page-4 && !(start&3) && end==start+4;
    }
};
struct Mail {
    // The hint is never evidence of ownership. The owner repeats every
    // validation using the live arena, page stamp and full dirty range set.
    struct Writer{U address{},handle{},tick{},epoch{};};
    std::array<Writer,Slots> writers{}; // cache owner only
    std::array<std::atomic<U>,Slots> hints{},serials{};
    std::atomic<U> epoch{1};
    std::atomic<bool> pending{false};
    std::mutex gate;
    std::shared_ptr<Request> entry;
    std::atomic<U> posted{},hit{},fallback{},late{},declined{},busy{},savedBytes{},elapsed{},worst{};
    void hint(U a,U n,U handle,U tick){
        if(n==4 && !(a&3) && onePage(a,n)){
            const auto ix=(a>>12)%Slots;
            serials[ix].fetch_add(1,std::memory_order_acq_rel);
            writers[ix]={a,handle,tick,epoch.load(std::memory_order_acquire)};
            hints[ix].store(page(a),std::memory_order_release);
            serials[ix].fetch_add(1,std::memory_order_release);
        }
    }
    void invalidate(){epoch.fetch_add(1,std::memory_order_acq_rel);}
    std::shared_ptr<Request> post(const void* owner,U a,U n,bool w,bool publish=true){
        if(!w || n!=8 || !onePage(a,n))return {};
        auto ix=(a>>12)%Slots;
        const U serial=serials[ix].load(std::memory_order_acquire);
        if(!serial || (serial&1) || hints[ix].load(std::memory_order_acquire)!=page(a) ||
           !enabled())return {};
        std::unique_lock lk(gate,std::try_to_lock);
        if(!lk || entry){++busy;return {};}
        auto r=std::make_shared<Request>(owner,a,n,w,epoch.load(std::memory_order_acquire));
        r->serial=serial;
        entry=r;++posted;
        pending.store(publish,std::memory_order_release);
        return r;
    }
    void arm(const std::shared_ptr<Request>& r){
        // Publish only after the ordinary FIFO owns the fallback callback.
        // The callback may have finished before SendCommand returned.
        std::scoped_lock lk(gate);
        if(entry==r)pending.store(true,std::memory_order_release);
    }
    template<typename F>
    bool poll(const void* owner,F&& perform){
        if(!pending.load(std::memory_order_acquire))return false;
        std::unique_lock lk(gate,std::try_to_lock);
        if(!lk || !entry || entry->owner!=owner || !pending.load(std::memory_order_relaxed))return false;
        // Repeated GPU fence queries on every draw compete with command
        // recording. Bound retries only after an unfinished fence.
        if(entry->nextCheck && now()<entry->nextCheck)return false;
        // No submit, wait, buffer allocation or copy queue use in perform.
        auto result=entry->epoch==epoch.load(std::memory_order_acquire) &&
                    entry->serial==serials[(entry->address>>12)%Slots].load(std::memory_order_acquire)?
            perform(*entry):Result::Declined;
        if(result==Result::Pending){entry->nextCheck=now()+96;++late;return false;}
        pending.store(false,std::memory_order_release);
        if(result==Result::Declined){++declined;return false;}
        auto r=std::move(entry);
        const U us=now()-r->start;
        ++hit;savedBytes+=4;elapsed+=us;
        if(us>worst.load(std::memory_order_relaxed))worst.store(us,std::memory_order_relaxed);
#ifdef FIRST481_TEST
        testTime.store(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
        lk.unlock();
        r->done.release();
        return true;
    }
    template<typename F>
    void finish(const std::shared_ptr<Request>& r,F&& normal){
        {
            std::scoped_lock lk(gate);
            if(entry!=r)return; // already served, even if another request now occupies the slot
            pending.store(false,std::memory_order_release);
            entry.reset();++fallback;
        }
        normal();
        r->done.release();
    }
};
inline Mail mail;
} // namespace Ready481
