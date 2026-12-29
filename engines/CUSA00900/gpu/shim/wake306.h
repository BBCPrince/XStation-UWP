/* SPDX-License-Identifier: GPL-2.0-or-later
 * Host placement hints. The input comes only from a currently valid,
 * CPU-owned range. It is NOT an authority on data, protection or lifetime.
 * A queued item is an address only. All file metadata is obtained live.
 * Both queue indices and the dedup bitmap are protected by pagein_mutex.
 * Dispatch foreground requests first. Never issue I/O from the producer.
 */
#define XS_WQ 2048u
typedef struct XsWake { unsigned n; uint32_t deadline; } XsWake;
static XsWake xs_queue[XS_WQ];
static unsigned xs_in,xs_out;
static uint64_t xs_pending[XS_N/64];
static unsigned xs_enqueued,xs_dropped,xs_live,xs_late,xs_weak,xs_restored,xs_swept;
static uint64_t xs_time;
static void xs_warm_push(unsigned n,uint32_t now){
    if(n>=XS_N)return;
    const uint64_t bit=UINT64_C(1)<<(n&63);
    uint64_t *word=xs_pending+(n>>6);
    if(*word&bit)return;
    if(xs_in-xs_out>=XS_WQ){++xs_dropped;return;}
    *word|=bit;
    XsWake *item=xs_queue+((xs_in++)&(XS_WQ-1));
    item->n=n; item->deadline=now+1050;
    __atomic_fetch_add(&xs_enqueued,1,__ATOMIC_RELAXED);
}
static XsWake xs_warm_pop(void){
    XsWake h=xs_queue[(xs_out++)&(XS_WQ-1)];
    xs_pending[h.n>>6]&=~(UINT64_C(1)<<(h.n&63));
    return h;
}
void xs_warm_offer(uintptr_t a,uint64_t bytes){
    if(!pager_active || a<XS_FIRST || xs_index(a)>=XS_N ||
       bytes<32768 || bytes>4194304 || xs_index(a+bytes-1)>=XS_N)return;
    unsigned hits[65],n=0;
    for(uintptr_t p=a&~(uintptr_t)(PRIVATE_CHUNK-1);p<a+bytes;p+=PRIVATE_CHUNK){
        PagerEntry* e=pager_entry(p,0);
        if(!e)continue;
        const unsigned s=__atomic_load_n(&e->state,__ATOMIC_ACQUIRE);
        if(s==PG_EVICTED || s==PG_SWEPT)hits[n++]=(unsigned)xs_index(p);
    }
    if(!n)return;
    const uint32_t now=(uint32_t)GetTickCount64();
    pthread_mutex_lock(&pagein_mutex);
    const int signal=xs_in==xs_out;
    for(unsigned i=0;i<n;++i)xs_warm_push(hits[i],now);
    if(signal)pthread_cond_signal(&pagein_wake);
    pthread_mutex_unlock(&pagein_mutex);
}
/* Only the page-in helper calls these functions. Bound admission as
 * well as service rate; a large prediction cannot force emergency eviction. */
static uint32_t xs_start,xs_tokens;
static int xs_admit(uint32_t now,uint64_t used,uint64_t cap){
    if(!used || used>=cap || cap-used<(UINT64_C(600)<<20))return 0;
    if(now-xs_start>=10000u || (!xs_start && !xs_tokens)){
        xs_start=now;xs_tokens=1280;
    }
    if(!xs_tokens)return 0;
    --xs_tokens;return 1;
}
static int xs_take_warm(void){
    if(__atomic_load_n(&pagein_queue,__ATOMIC_ACQUIRE) ||
       !TryAcquireSRWLockExclusive(&pager_lock))return 0;
    pager_holding=1;return 1;
}
static unsigned char xs_warm_buffer[65536];
static int xs_same_chunk(PagerEntry *e,uint32_t slot,uint64_t sum){
    return sum && e && e->state==PG_EVICTED && !e->pinned && e->slot==slot &&
           slot<pager_sums_capacity && pager_sums[slot]==sum;
}
static void xs_warm_one(XsWake h){
    const uint32_t now=(uint32_t)GetTickCount64();
    if((int32_t)(now-h.deadline)>=0){__atomic_fetch_add(&xs_late,1,__ATOMIC_RELAXED);return;}
    if(!pager_active || pager_urgent || !xs_take_warm())return;
    const uintptr_t chunk=XS_FIRST+((uintptr_t)h.n<<16);
    PagerEntry* e=pager_entry(chunk,0);
    if(!e || e->pinned){pager_give();return;}
    if(e->state==PG_SWEPT){
        pager_restore(chunk,e);pager_give();
        __atomic_fetch_add(&xs_swept,1,__ATOMIC_RELAXED);return;
    }
    if(e->state!=PG_EVICTED || pager_is_fill(e->slot) || xs_map_disabled || !xs_publishable(e)){pager_give();return;} /* a blank chunk needs no reading ahead */
    const uint32_t slot=e->slot;
    const uint64_t wanted=slot<pager_sums_capacity?pager_sums[slot]:0;
    const int cached404=enabled404 && xs404_get(&tier404,slot,chunk,wanted,xs_warm_buffer,1);
    pager_give();
    if(!wanted || !xs_admit(now,pager_app_usage(),pager_limit)){
        __atomic_fetch_add(&xs_weak,1,__ATOMIC_RELAXED);return;
    }
    if(__atomic_load_n(&pagein_queue,__ATOMIC_ACQUIRE))return;
    const uint64_t t=pager_qpc();
    OVERLAPPED at={0}; DWORD got=0;
    const uint64_t offset=(uint64_t)slot*PRIVATE_CHUNK;
    at.Offset=(DWORD)offset; at.OffsetHigh=(DWORD)(offset>>32);
    /* Single attempt outside all locks. The slot could have been freed
     * and reassigned while reading. Check again before committing. */
    if(!cached404 && (!ReadFile(pager_file,xs_warm_buffer,(DWORD)PRIVATE_CHUNK,&got,&at) ||
       got!=PRIVATE_CHUNK || pager_checksum(xs_warm_buffer)!=wanted))return;
    if(!xs_take_warm())return;
    e=pager_entry(chunk,0);
    if(xs_same_chunk(e,slot,wanted) && !pager_urgent &&
       (int32_t)((uint32_t)GetTickCount64()-h.deadline)<0){
        __atomic_fetch_add(&xs_live,1,__ATOMIC_RELAXED);
        if(pager_page_in_private(chunk,e,GetTickCount64(),xs_warm_buffer))
           __atomic_fetch_add(&xs_restored,1,__ATOMIC_RELAXED);
    }
    pager_give();
    if(pager_qpc_us>0)__atomic_fetch_add(&xs_time,(pager_qpc()-t)/pager_qpc_us,__ATOMIC_RELAXED);
}
#define XS_LOAD(n) __atomic_load_n(&xs_##n,__ATOMIC_RELAXED)
void xs_warm_report(unsigned f){
    if(XS_LOAD(enqueued))printf("XsWarm f=%u offered=%u late=%u budget=%u ready=%u restored=%u swept=%u us=%llu\n",
        f,XS_LOAD(enqueued),XS_LOAD(late),XS_LOAD(weak),XS_LOAD(live),XS_LOAD(restored),
        XS_LOAD(swept),(unsigned long long)XS_LOAD(time));
}
#undef XS_LOAD
