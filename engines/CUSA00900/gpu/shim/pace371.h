// SPDX-License-Identifier: GPL-2.0-or-later
// A single short, bounded yield is allowed per rendered frame, before
// acquiring a file handle, offset lock, guest page or buffer.
#pragma once
#include <stdint.h>
static __thread int xs_loader;
static volatile LONG xs_archive[MAX_FILES];
static volatile LONG xs_gate;
static volatile LONG xs_long_budget;
static volatile LONG64 xs_long_calls;
static unsigned xs_play_streak;
static unsigned xs_long_on;
static volatile LONG xs_surge;
void xs_pace_surge(unsigned frame){
    InterlockedExchange(&xs_surge,(LONG)frame);
}
static volatile LONG64 xs_yields,xs_awake,xs_slow,xs_time,xs_early;
static SRWLOCK xs_pace_guard=SRWLOCK_INIT;
static CONDITION_VARIABLE xs_pace_resume=CONDITION_VARIABLE_INIT;
static volatile LONG xs_waiter;
static LONG xs_frame(void){
    return InterlockedCompareExchange(&xs_gate,0,0);
}
static LONG64 xs_counter(void){
    LARGE_INTEGER n;QueryPerformanceCounter(&n);return n.QuadPart;
}
void xs_stream_worker(const char* name){
    xs_loader=name && !strcmp(name,"Core.Res.CacheableFileLoader");
}
static void xs_stream_open(int fd,int eligible){
    if(fd>=3 && fd<MAX_FILES)InterlockedExchange(&xs_archive[fd],eligible);
}
void xs_pace_tick(unsigned frame,unsigned draws,int on,int trace){
    static unsigned busy;
    const LONG last=InterlockedCompareExchange(&xs_surge,0,0);
    if(!on || !last || frame-(unsigned)last>480 || draws<650)busy=0;
    else if(draws>=1380)busy=1;
    // A load burst can start long after the mesh pool last had a surge.
    // Require sustained rendering and release immediately on thin/loading frames.
    if (!on || draws < 700) xs_play_streak=0;
    else if (xs_play_streak<90) ++xs_play_streak;
    xs_long_on=!busy && xs_play_streak>=90 && draws>=800;
    InterlockedExchange(&xs_long_budget,xs_long_on ? 1 : 0);
    InterlockedExchange(&xs_gate,(busy || xs_long_on)?(LONG)frame:0);
    if(InterlockedCompareExchange(&xs_waiter,0,0) && TryAcquireSRWLockExclusive(&xs_pace_guard)){
        WakeConditionVariable(&xs_pace_resume);
        ReleaseSRWLockExclusive(&xs_pace_guard);
    }
    if(!(frame&7u) && trace){
        static LONG64 last;
        const LONG64 total=InterlockedCompareExchange64(&xs_yields,0,0);
        if(total!=last){
            if (xs_long_on) printf("XsFlow451 group=%u parked=%lld draws=%u\n",frame/8-1,
                (long long)InterlockedCompareExchange64(&xs_long_calls,0,0),draws);
            LARGE_INTEGER f;QueryPerformanceFrequency(&f);
            last=total;
            printf("XsRate group=%u yields=%lld early=%lld awake=%lld late=%lld us=%lld\n",
                   frame/8-1,(long long)total,(long long)xs_early,(long long)xs_awake,
                   (long long)xs_slow,(long long)xs_time*1000000/f.QuadPart);
        }
    }
}
static void xs_pace(int fd,uint64_t amount) {
    if(!xs_loader || fd<3 || fd>=MAX_FILES || amount<16384 || amount>65536 ||
       !InterlockedCompareExchange(&xs_archive[fd],0,0))return;
    static __thread unsigned used;
    static __thread LONG last,parked;
    LONG now=xs_frame();
    if(!now){used=0;return;}
    if(now!=last){used=0;last=now;}
    used+=amount;
    const int wide=InterlockedCompareExchange(&xs_long_budget,0,0);
    if(used<=(wide ? 1280u : 768u)*1024u || parked==now)return;
    const int saved=errno;
    parked=now;
    if(!TryAcquireSRWLockExclusive(&xs_pace_guard))return;
    InterlockedExchange(&xs_waiter,1);
    if(xs_frame()==now){
        const LONG64 begin=xs_counter();
        BOOL woke=SleepConditionVariableSRW(&xs_pace_resume,&xs_pace_guard,18,0);
        LONG64 cost=xs_counter()-begin;
        InterlockedExchangeAdd64(&xs_time,cost);
        InterlockedIncrement64(woke?&xs_awake:&xs_slow);
        InterlockedIncrement64(&xs_yields);
        if(wide)InterlockedIncrement64(&xs_long_calls);
    }else InterlockedIncrement64(&xs_early);
    InterlockedExchange(&xs_waiter,0);
    ReleaseSRWLockExclusive(&xs_pace_guard);
    const LONG f=xs_frame();
    if(f!=now){used=(unsigned)amount;last=f;}
    errno=saved;
}
