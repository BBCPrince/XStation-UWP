// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
enum { XS506_MESH, XS506_IMAGE, XS506_LZ, XS506_UPLOAD, XS506_KINDS };
unsigned xs506_enabled(void);
unsigned xs506_reserve(void);
unsigned xs506_claim(unsigned kind, unsigned kib, uint64_t roomMiB);
void xs506_held(unsigned kind, unsigned kib);
unsigned xs506_mesh(uint64_t room, unsigned parked, unsigned live, unsigned legacy);
unsigned xs506_texture(uint64_t room,unsigned legacy);
unsigned xs506_warm(uint64_t room);
unsigned xs506_overlap(uint64_t room);
#ifdef __cplusplus
}
#endif

#ifdef XS506_OWNER
// Only the pager publishes new epochs. Each CAS charges the current epoch
// once. Live grants are still subject to the allocator's own pressure check.
// Counters describe memory already in TotalCommitUsage; never add it twice.
typedef struct {
    uint64_t ledger; // epoch:32 | discretionary allowance in KiB:32
    unsigned on,reserve,held[XS506_KINDS],grants[XS506_KINDS],denied[XS506_KINDS];
    unsigned last,quiet,burst,limit,low,lastReport;
} XsMemory506;
static XsMemory506 shared506;
#define READ506(x) __atomic_load_n(&(x),__ATOMIC_RELAXED)
#define PUT506(x,v) __atomic_store_n(&(x),(v),__ATOMIC_RELAXED)
unsigned xs506_enabled(void){return READ506(shared506.on);}
unsigned xs506_reserve(void){return READ506(shared506.reserve);}
void xs506_held(unsigned kind,unsigned kib) {
    if(kind<XS506_KINDS && xs506_enabled())PUT506(shared506.held[kind],kib);
}
static void xs506_init(unsigned enable,unsigned limit) {
    shared506.limit=limit>5120?5120:limit;
    shared506.low=shared506.limit;
    PUT506(shared506.reserve,384);
    PUT506(shared506.on,enable && limit>=2048);
}
// 100 ms samples. Increase reserve as streaming accelerates. Wait for
// sustained recovery before refilling idle pools. Only one writer here.
static void xs506_sample(uint64_t used,unsigned banks,unsigned now) {
    XsMemory506* s=&shared506;
    if(!xs506_enabled())return;
    const unsigned cap=s->limit;
    const unsigned room=(!used || used>=((uint64_t)cap<<20))?0:
                        (unsigned)((((uint64_t)cap<<20)-used)>>20);
    const unsigned down=s->last>room?s->last-room:0;
    if(room<352 || down>=24){s->burst=8;s->quiet=0;}
    else if(s->burst)--s->burst;
    else if(s->quiet<6)++s->quiet;
    unsigned reserve=s->burst?448:s->quiet<4?400:368;
    if(down>=64)reserve=512;
    if(room<s->low)s->low=room;
    s->last=room;
    xs506_held(XS506_LZ,banks*512);
    // Headroom bounds the shared growth envelope; the first 8 MiB is
    // reserved for small streaming requests before a spare mesh can grow.
    unsigned kib=room>reserve?(room-reserve)*1024u:0;
    unsigned window=s->burst?12288u:32768u;
    if(kib>window)kib=window;
    PUT506(s->reserve,reserve);
    uint64_t seq=(READ506(s->ledger)>>32)+1;
    __atomic_store_n(&s->ledger,(seq<<32)|kib,__ATOMIC_RELEASE);
    if(now-s->lastReport>=1000){
        fprintf(stderr,"XsBudget506 tick=%u room=%u low=%u reserve=%u burst=%u freeKiB=%u heldKiB=%u,%u,%u,%u grantKiB=%u,%u,%u,%u denied=%u,%u,%u,%u\n",
                now,room,s->low,reserve,s->burst,kib,
                READ506(s->held[0]),READ506(s->held[1]),READ506(s->held[2]),READ506(s->held[3]),
                READ506(s->grants[0]),READ506(s->grants[1]),READ506(s->grants[2]),READ506(s->grants[3]),
                READ506(s->denied[0]),READ506(s->denied[1]),READ506(s->denied[2]),READ506(s->denied[3]));
        s->lastReport=now;s->low=room;
    }
}
unsigned xs506_claim(unsigned kind,unsigned kib,uint64_t roomMiB) {
    XsMemory506* s=&shared506;
    if(!xs506_enabled())return 1;
    if(kind>=XS506_KINDS || !kib)return 0;
    uint64_t cur=__atomic_load_n(&s->ledger,__ATOMIC_ACQUIRE);
    for(unsigned i=0;i<5;i++){
        const unsigned reserve=xs506_reserve();
        const unsigned cushion=kind==XS506_MESH?8192:0;
        if(kind==XS506_LZ && roomMiB>=280 && READ506(s->held[XS506_LZ])<96*1024 && roomMiB<reserve+1) return 1;
        if(roomMiB<reserve+(kib+1023)/1024 ||
           (uint32_t)cur<kib+cushion)break;
        if(__atomic_compare_exchange_n(&s->ledger,&cur,cur-kib,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)){
            __atomic_fetch_add(&s->grants[kind],kib,__ATOMIC_RELAXED);
            return 1;
        }
    }
    __atomic_fetch_add(&s->denied[kind],1u,__ATOMIC_RELAXED);
    return 0;
}
unsigned xs506_mesh(uint64_t room,unsigned parked,unsigned live,unsigned legacy) {
    if(!xs506_enabled())return legacy;
    if(room<288 || live>=112 || parked>14)return 0;
    // Small cache of reusable slabs, shed ahead of the 256 MiB emergency.
    // Cap large background refills while prediction or compressed banks are busy.
    // XStation 2026-12-28: 6 ready blocks at most (were up to 12); in 35 minutes of play more than 6 were taken
    // within a second only 24 times.
    unsigned limit=room<320?2:room<352?4:6;
    if(READ506(shared506.held[XS506_LZ])>=128*1024 && limit>8)limit=8;
    if(limit>112-live)limit=112-live;
    if(legacy<parked)legacy=parked;
    return legacy>limit?limit:legacy;
}
unsigned xs506_texture(uint64_t room,unsigned legacy) {
    if(!xs506_enabled() || room<288)return legacy;
    if(room<320)return 4;
    return legacy;
}
unsigned xs506_overlap(uint64_t room) {
    if(!xs506_enabled() || room<288 || room>=320)return 0;
    // Lend an existing 16 MiB ring block one submission only after the
    // idle mesh pool has yielded at least 80 MiB. No new growth.
    return READ506(shared506.held[XS506_MESH])<=32*1024 &&
           READ506(shared506.held[XS506_IMAGE])<=16*1024;
}
unsigned xs506_warm(uint64_t room){
    if(!xs506_enabled())return room>=512;
    // A completed block is already charged. Never admit a fourth block.
    return room>=xs506_reserve() && room>=400 &&
           READ506(shared506.held[XS506_MESH])<=80*1024;
}
#undef READ506
#undef PUT506
#endif

