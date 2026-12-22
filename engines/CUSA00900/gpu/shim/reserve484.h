// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <atomic>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstddef>

// The reservation is a priority within the regular pool. No allocation,
// binding, outstanding command, or guest memory belongs to this class.
namespace Reserve484 {
using U=std::uint64_t;
using A=std::atomic<U>;
static_assert(A::is_always_lock_free);
inline constexpr unsigned lifetime=1800, period=300, banks=1+lifetime/period;
inline constexpr U unit=65536, units=96, budget=unit*units;
// A rolling set of bounded counters. One new offer cannot refresh earlier
// groups. The first offer timestamps each group, so no request lasts more
// than lifetime frames. A contested entry can lose a hint, never a resource.
inline A pending[banks][1024]{};
inline A dropped{},forecastAge{},consumed{},consumedLate{},trimOther{},trimLast{},
         wanted{},backed{},roomMiB{},skipLow{},made{},extremelyOld{},lagged{};
inline unsigned group(unsigned k){
    k^=k>>16;k*=0x7feb352du;k^=k>>15;k*=0x846ca68bu;k^=k>>16;
    return (k&255u)<<2;
}
inline unsigned age(U f,U word){return unsigned(f-(word>>40))&0xffffffu;}
inline unsigned count(U word){return unsigned(word>>32)&255u;}
inline void offer(unsigned k,U f){
    if(!k)return;
    auto* base=pending[(f/period)%banks]+group(k);
    for(unsigned retry=0;retry<4;++retry){
        A* chosen=nullptr;U prior=0;
        for(unsigned i=0;i<4;++i){
            U old=base[i].load(std::memory_order_relaxed);
            if(unsigned(old)==k){chosen=&base[i];prior=old;break;}
            if(!chosen && (!count(old)||age(f,old)>lifetime)){chosen=&base[i];prior=old;}
        }
        if(!chosen)break;
        U next=(f<<40)|(U(1)<<32)|k;
        const auto dt=age(f,prior);
        if(unsigned(prior)==k&&count(prior)&&(dt<period||dt==0xffffffu)){
            if(count(prior)>=192)return;
            next=prior+(U(1)<<32);
        }
        if(chosen->compare_exchange_strong(prior,next,std::memory_order_relaxed))return;
    }
    ++dropped;
}
struct Signal{unsigned total{},recent{};};
inline Signal peek(unsigned k,U f,bool pop=false){
    Signal r;
    if(!k)return r;
    unsigned slot=group(k);
    // Consume oldest first. Do not let a later upload renew an old forecast.
    A* oldest=nullptr;U prior=0;
    for(unsigned j=0;j<banks;++j){
        auto* base=pending[((f/period)+1+j)%banks]+slot;
        for(unsigned i=0;i<4;++i){
            const U v=base[i].load(std::memory_order_relaxed);
            if(unsigned(v)!=k)continue;
            const auto dt=age(f,v),n=count(v);
            if(dt<=lifetime&&n){
                if(!oldest){oldest=&base[i];prior=v;}
                r.total+=n;
                if(dt<=120)r.recent+=n;
            }
            break;
        }
    }
    if(pop&&oldest&&oldest->compare_exchange_strong(prior,prior-(U(1)<<32),std::memory_order_relaxed)){
        if(age(f,prior)>120)++forecastAge;
    }
    r.total=std::min(r.total,192u);r.recent=std::min(r.total,r.recent);
    return r;
}
inline void reset(){
    for(auto& b:pending)for(auto& x:b)x.store(0,std::memory_order_relaxed);
    wanted=0;backed=0;roomMiB=0;
}
// The worker is the only writer of plans, inside the existing stock lock.
// Each layout gets credit at its largest observed allocation size, rounded
// up to 64 KiB. A ready image always takes precedence over another blank.
struct Layout {
    unsigned target{},goal{},recent{},cost{1};
    void observe(U bytes){
        cost=std::max(cost,unsigned((bytes+unit-1)/unit));
        target=std::min(target,unsigned(units)/cost);
    }
};
struct Plan {
    U last=0;
    unsigned allocated=0;
    template<class Shapes> void assign(Shapes& shapes,U f){
        if(last==f)return;
        last=f;allocated=0;
        unsigned total=0;
        for(auto& x:shapes){
            auto& p=x.reserve484;
            const auto h=peek(x.streamKey,f);
            const auto ready=unsigned(x.ready.size());
            p.goal=h.total>ready?h.total-ready:0;
            p.recent=h.recent>ready?h.recent-ready:0;
            // Count recent demand twice to avoid starvation by old bursts.
            total+=(p.goal+p.recent)*p.cost;
        }
        unsigned left=unsigned(units),held=0;
        for(auto& x:shapes){
            auto& p=x.reserve484;
            const unsigned weight=(p.goal+p.recent)*p.cost;
            const unsigned part=total?(left*weight+total/2)/total:0;
            p.target=std::min({p.goal,left/p.cost,(part+p.cost/2)/p.cost});
            left-=p.target*p.cost;
            total-=weight;
        }
        // Give unused credits to other eligible layouts. Never exceed 6 MiB.
        for(auto& x:shapes){
            auto& p=x.reserve484;
            auto extra=std::min(p.goal-p.target,left/p.cost);
            p.target+=extra;left-=extra*p.cost;
            held+=std::min(p.target,unsigned(x.blank.size()))*p.cost;
        }
        allocated=unsigned(units)-left;
        wanted.store(allocated,std::memory_order_relaxed);
        backed.store(held,std::memory_order_relaxed);
    }
};
// Select surplus first. Under hard pressure the targets never veto a drop.
template<class Shapes> inline std::size_t trim(const Shapes& shapes){
    auto pick=shapes.size();
    unsigned score=0;
    for(std::size_t j=0;j<shapes.size();++j){
        auto& x=shapes[j];const auto n=unsigned(x.blank.size());
        if(!n)continue;
        const auto keep=x.reserve484.target;
        const auto s=n>keep?256u+n-keep:n;
        if(s>score){score=s;pick=j;}
    }
    return pick;
}
inline void report(U tick,U count,U f) {
    const U recentUsed=consumed.exchange(0),low=consumedLate.exchange(0),
        age=forecastAge.exchange(0),first=trimOther.exchange(0),last=trimLast.exchange(0),
        fill=made.exchange(0),longage=lagged.exchange(0),stale=extremelyOld.exchange(0);
    if(count>=48 || f%240==0 || (low&&count>=24)){
        std::printf("XsReserve484 tick=%llu roomMiB=%llu targetKiB=%llu backedKiB=%llu used=%llu lowUsed=%llu lateHints=%llu filled=%llu dropExtra=%llu dropHeld=%llu age121_1800=%llu ageOver1800=%llu skippedLow=%llu lost=%llu\n",
            tick,roomMiB.load(),wanted.load()*64,backed.load()*64,recentUsed,low,age,fill,first,last,longage,stale,skipLow.load(),dropped.load());
    }
}
} // namespace Reserve484
