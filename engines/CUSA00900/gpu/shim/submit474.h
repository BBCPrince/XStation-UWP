// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdint>
namespace XsSubmit474 {
using U=std::uint64_t;
using Clock=std::chrono::steady_clock;
inline U ns(){return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();}
struct Origin { U rva;char type; };
inline thread_local Origin current{};
struct Mark {
    Origin saved=current;
    Mark(U addr,char kind){current={addr,kind};}
    ~Mark(){current=saved;}
};
struct Sample {
    Origin site;
    U locked,sync,copy,driver,cleanup,total;
};
struct Events {
    // Single producer at a time (existing scheduler submit_mutex).
    // One consumer, the same frame reporter that snapshots the legacy counters.
    static constexpr unsigned Capacity=2048;
    std::array<Sample,Capacity> data{};
    alignas(64) std::atomic<U> published{},lost{};
    alignas(64) std::atomic<U> consumed{};
    unsigned reports{};
    void push(Sample sample) {
        const auto n=published.load(std::memory_order_relaxed);
        if(n-consumed.load(std::memory_order_acquire)>=Capacity){
            lost.fetch_add(1,std::memory_order_relaxed); return;
        }
        data[n%Capacity]=sample;
        published.store(n+1,std::memory_order_release);
    }
    void frame(U tick,U dt,U started) {
        const auto end=published.load(std::memory_order_acquire);
        auto start=consumed.load(std::memory_order_relaxed);
        const auto dropped=lost.exchange(0,std::memory_order_relaxed);
        const auto count=end-start;
        if((count<16 && dt<=24000 && !dropped) || reports>=384) {
            consumed.store(end,std::memory_order_release);return;
        }
        struct Row {Sample sum{};unsigned n{};};
        Row rows[32]{};
        unsigned used=0,unmatched=0;
        for(;start<end;++start){
            const auto& x=data[start%Capacity];
            unsigned i=0;
            for(;i<used;++i)if(rows[i].sum.site.rva==x.site.rva && rows[i].sum.site.type==x.site.type)break;
            if(i==32){++unmatched;continue;}
            if(i==used)++used;
            auto& r=rows[i];auto& s=r.sum;
            s.site=x.site;++r.n;
            s.locked+=x.locked;s.sync+=x.sync;s.copy+=x.copy;
            s.driver+=x.driver;s.cleanup+=x.cleanup;s.total+=x.total;
        }
        consumed.store(end,std::memory_order_release);
        // No logging while holding submit_mutex. A long submission can start
        // in one display interval and complete in the next; report both counts.
        ++reports;
        std::printf("XsSubmit474 tick=%llu dt=%llu started=%llu completed=%llu dropped=%llu unmatched=%u sites=%u\n",
            (unsigned long long)tick,(unsigned long long)dt,(unsigned long long)started,
            (unsigned long long)count,(unsigned long long)dropped,unmatched,used);
        for(unsigned i=0;i<used;++i) {
            const auto& s=rows[i].sum;
            std::printf("XsSite474 tick=%llu op=%c rva=%llx n=%u total_us=%llu lock_us=%llu record_us=%llu copies_us=%llu driver_us=%llu tail_us=%llu\n",
                (unsigned long long)tick,s.site.type?s.site.type:'?',(unsigned long long)s.site.rva,rows[i].n,
                (unsigned long long)(s.total/1000),(unsigned long long)(s.locked/1000),
                (unsigned long long)(s.sync/1000),(unsigned long long)(s.copy/1000),
                (unsigned long long)(s.driver/1000),(unsigned long long)(s.cleanup/1000));
        }
    }
};
inline Events events;
}
