/* SPDX-License-Identifier: GPL-2.0-or-later
 * Admission and eviction decisions only. No ownership or address translation.
 * All units are 64 KiB chunks, MiB of headroom, and milliseconds. */
#pragma once
#include <stdint.h>
typedef struct {
    unsigned cap, scan, dwell, room, target, protect, backoff, emergency;
} XsBudget398;

static inline XsBudget398 xs_budget398(uint64_t used,uint64_t limit,uint64_t floor_bytes,
                         uint64_t rise, uint64_t returned2,uint64_t returned10,uint64_t out10) {
    XsBudget398 z={0};
    z.emergency=1;
    /* Unknown budget, low headroom and rapid climbs retain the original
       recovery path. Never delay emergency allocations or room making. */
    if(!used || used>=limit || limit<(UINT64_C(2048)<<20))return z;
    const uint64_t room=(limit-used)>>20;
    if(room<576 || (room<800 && rise>=(UINT64_C(128)<<20)))return z;
    z.room=(unsigned)room;
    z.emergency=0;
    const int pressure=room<700;
    const int burst=returned2>=64 || (returned10>=200 && returned10>=out10/2+out10%2);
    z.backoff=burst;
    z.protect=1;
    /* Reclaim toward ~800 MiB free. Retain another 64 MiB of working
       data during a burst. Avoid pushing new pages out on every small rise. */
    z.target=burst?736:800;
    const uint64_t desired=limit-((uint64_t)z.target<<20);
    const uint64_t floor=desired>floor_bytes?desired:floor_bytes;
    const uint64_t available=used>floor?(used-floor)>>16:0;
    const unsigned rate=pressure?(burst?16u:64u):(burst?0u:12u);
    z.cap=available<rate?(unsigned)available:rate;
    z.scan=pressure?(burst?32u:96u):(burst?0u:16u);
    /* Leave some cold candidates queued before the next surge. */
    if(!available && (room>=896 || used<=floor_bytes))z.scan=0;
    z.dwell=pressure?(burst?6000u:3000u):(burst?30000u:12000u);
    return z;
}

/* Zone state is private to the pager lock. It tracks recent demand only.
   Wrong predictions cannot authorize or alter any memory access. */
typedef struct {
    uint32_t at;
    uint8_t last,valid;
} XsRun398;
static inline int xs_recent398(const XsRun398 *r,uint32_t now) {
    return r->valid && (uint32_t)(now-r->at)<8000u;
}
static inline int xs_direction398(XsRun398 *r,unsigned index,uint32_t now){
    const int here=(int)(index&31u);
    const int step=here-(int)r->last;
    const int ok=r->valid && (uint32_t)(now-r->at)<=120u && (step==1 || step==-1);
    r->at=now; r->last=(uint8_t)here; r->valid=1;
    return ok ? step : 0;
}
static inline int xs_next398(unsigned k,int step,unsigned distance){
    if((step!=1 && step!=-1) || k>=131072u || !distance || distance>6)return -1;
    const int n=(int)k+step*(int)distance;
    return n>=0 && (unsigned)n/32u==k/32u ? n : -1;
}
