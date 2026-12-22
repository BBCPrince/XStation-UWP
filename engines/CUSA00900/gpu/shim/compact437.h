/* SPDX-License-Identifier: GPL-2.0-or-later
 * Optional compressed mirror. The file always remains authoritative.
 * Only the single background evictor may call xs404_pack. Publication,
 * lookup, slot invalidation and trimming are serialized by pager_lock.
 */
#pragma once
#include <stdint.h>
#include <string.h>
#include <lz4.h>
enum { XS404_CHUNK=65536, XS404_LIMIT=32768, XS404_SLOTS=32768,
       XS404_SECTOR=524288, XS404_COUNT=400 };
typedef struct {
    unsigned char *data;
    uint64_t generation;
    uint32_t tail,priority;
} Xs404Sector;
typedef struct {
    uintptr_t guest;
    uint64_t generation;
    uint32_t offset;
    uint16_t bytes;
    uint16_t sector;
} Xs404Index;
typedef struct {
    Xs404Sector bank[XS404_COUNT];
    Xs404Index entries[XS404_SLOTS];
    uint64_t epoch,accepted,bytes,tries,hits,misses,bad,warm,trims;
    uint32_t count,head[2];
    uint64_t preferred,preferred_hits;
} Xs404Cache;
typedef struct {
    LZ4_stream_t state;
    unsigned char packed[XS404_LIMIT];
} Xs404Scratch;
static inline int xs404_pack(Xs404Scratch *p,const unsigned char *raw){
    if(!p || !raw || LZ4_sizeofState()>(int)sizeof(p->state))return 0;
    return LZ4_compress_fast_extState(&p->state,(const char*)raw,(char*)p->packed,
                                      XS404_CHUNK,XS404_LIMIT,3);
}
static inline int xs404_valid(int n){return n>0 && n<=XS404_LIMIT;}
static inline void xs404_forget(Xs404Cache *p,uint32_t slot){
    if(slot<XS404_SLOTS)p->entries[slot].bytes=0;
}
static inline int xs404_space(const Xs404Cache *p,int n,unsigned lane){
    if(!xs404_valid(n) || lane>1 || p->head[lane]>=p->count)return 0;
    const Xs404Sector *b=&p->bank[p->head[lane]];
    return b->priority==lane && b->tail<=XS404_SECTOR-(unsigned)n;
}
/* Keep learned data separate. Both lanes can borrow all unused storage.
 * Under pressure an ordinary insertion can reclaim a priority sector only
 * when that lane owns more than three quarters of the available sectors. */
static inline unsigned xs404_victim(const Xs404Cache *p,unsigned lane){
    unsigned best[2]={XS404_COUNT,XS404_COUNT},hot=0;
    for(unsigned i=0;i<p->count;++i){
        const unsigned k=p->bank[i].priority;
        hot+=k;
        if(best[k]==XS404_COUNT || p->bank[i].generation<p->bank[best[k]].generation)best[k]=i;
    }
    if(lane==0 && hot*4>p->count*3)return best[1];
    if(lane==1 && hot*4>=p->count*3 && hot)return best[1];
    return best[0];
}
static inline void xs404_begins(Xs404Cache *p,Xs404Sector *b){
    /* A wrapped epoch must never resurrect entries. */
    if(!++p->epoch){memset(p->entries,0,sizeof(p->entries));++p->epoch;}
    b->generation=p->epoch;
    b->tail=0;
}
static inline int xs404_add(Xs404Cache *p,unsigned char *storage,unsigned lane){
    if(lane>1 || !storage || p->count>=XS404_COUNT)return 0;
    p->head[lane]=p->count++;
    Xs404Sector *b=&p->bank[p->head[lane]];
    b->data=storage;b->priority=lane;
    xs404_begins(p,b);
    return 1;
}
static inline unsigned char *xs404_detach(Xs404Cache *p){
    if(!p->count)return NULL;
    Xs404Sector *b=&p->bank[--p->count];
    unsigned char *ptr=b->data;
    b->generation=0;b->data=NULL;b->tail=0;
    if(p->head[b->priority]>=p->count)p->head[b->priority]=XS404_COUNT;
    ++p->trims;
    return ptr;
}
static inline void xs404_put(Xs404Cache *p,uint32_t slot,uintptr_t page,
                             const unsigned char *data,int n,unsigned lane){
    xs404_forget(p,slot);
    if(slot>=XS404_SLOTS || !p->count || lane>1 || !data || !xs404_valid(n))return;
    if(!xs404_space(p,n,lane)){
        unsigned victim=xs404_victim(p,lane);
        if(victim>=p->count)return;
        p->head[lane]=victim;
        p->bank[victim].priority=lane;
        xs404_begins(p,&p->bank[victim]);
    }
    Xs404Sector *b=&p->bank[p->head[lane]];
    memcpy(b->data+b->tail,data,(size_t)n);
    p->entries[slot]=(Xs404Index){page,b->generation,b->tail,(uint16_t)n,(uint16_t)p->head[lane]};
    b->tail+=(uint32_t)n;
    p->preferred+=lane;++p->accepted;p->bytes+=(unsigned)n;
}
static inline int xs404_get(Xs404Cache *p,uint32_t slot,uintptr_t page,uint64_t sum,
                             unsigned char *target,int warm){
    if(slot>=XS404_SLOTS || !sum || !target)return 0;
    Xs404Index *e=&p->entries[slot];
    if(!xs404_valid(e->bytes)||e->guest!=page||e->sector>=p->count){
        ++p->misses;return 0;
    }
    Xs404Sector *b=&p->bank[e->sector];
    if(!b->data || !e->generation || b->generation!=e->generation ||
       b->tail>XS404_SECTOR || e->bytes>b->tail || e->offset>b->tail-e->bytes){
        ++p->misses;return 0;
    }
    int got=LZ4_decompress_safe((const char*)(b->data+e->offset),(char*)target,
                                e->bytes,XS404_CHUNK);
    if(got!=XS404_CHUNK || pager_checksum(target)!=sum){
        e->bytes=0;++p->bad;return 0;
    }
    if(warm)++p->warm;else { ++p->hits;p->preferred_hits+=b->priority; }
    return 1;
}
static inline unsigned xs404_room(uint64_t used,uint64_t limit){
    return used && limit>used && limit-used<(UINT64_C(1)<<52)?
           (unsigned)((limit-used)>>20):0u;
}
