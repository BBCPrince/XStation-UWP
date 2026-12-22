/* SPDX-License-Identifier: GPL-2.0-or-later
 * Forward only cold chunks of an identified model to the existing page-in
 * helper. This producer performs no I/O, mapping or waiting. The helper gives
 * foreground faults priority and rechecks ownership before publication.
 */
unsigned xs_cold419(uintptr_t at,uint64_t bytes) {
    if(!pager_active || pager_urgent || !bytes || bytes>4194304 ||
        at<XS_FIRST || at>=XS_FIRST+((uint64_t)XS_N<<16) ||
        bytes>XS_FIRST+((uint64_t)XS_N<<16)-at ||
        __atomic_load_n(&pagein_queue,__ATOMIC_ACQUIRE) ||
        !TryAcquireSRWLockShared(&pager_lock))return 0;
    unsigned cold[24],n=0;
    for(uintptr_t p=at&~(uintptr_t)(PRIVATE_CHUNK-1);p<at+bytes && n<24;p+=PRIVATE_CHUNK){
        PagerEntry* e=pager_entry(p,0);
        if(!e || e->pinned)continue;
        if(e->state==PG_SWEPT || (e->state==PG_EVICTED && !xs_map_disabled &&
            xs_publishable(e)))cold[n++]=(unsigned)xs_index(p);
    }
    ReleaseSRWLockShared(&pager_lock);
    if(!n || pthread_mutex_trylock(&pagein_mutex))return 0;
    const uint32_t now=(uint32_t)GetTickCount64();
    const unsigned prior=xs_in;
    if(!pagein_queue && !pager_urgent){
        for(unsigned j=0;j<n && xs_in-xs_out<64;++j){
            const unsigned before=xs_in;
            xs_warm_push(cold[j],now);
            if(xs_in!=before)xs_queue[before&(XS_WQ-1)].deadline=now+180;
        }
        if(xs_in!=prior && xs_out==prior)pthread_cond_signal(&pagein_wake);
    }
    const unsigned added=xs_in-prior;
    pthread_mutex_unlock(&pagein_mutex);
    return added;
}
