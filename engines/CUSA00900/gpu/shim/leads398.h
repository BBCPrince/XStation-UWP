/* SPDX-License-Identifier: GPL-2.0-or-later
 * Called under pager_lock after a foreground restore. Only enqueue numeric
 * hints. The existing helper checks mapping, slot, generation via checksum,
 * protection and available commit before publishing. Never block on a worker. */
static void xs_predict398(uintptr_t chunk){
    if(!xs_adaptive398 || chunk<XS_FIRST || xs_index(chunk)>=XS_N)return;
    unsigned k=(unsigned)xs_index(chunk);
    const uint32_t now=(uint32_t)GetTickCount64();
    int step=xs_direction398(&xs_recent_zones398[k>>5],k,now);
    leadOffer475(chunk,step);
    if(!step || !xs_predict_on398 || !__atomic_load_n(&xs_may_warm398,__ATOMIC_ACQUIRE))return;
    static unsigned issued;
    static uint32_t begin;
    if(now-begin>=1000u){begin=now;issued=0;}
    if(issued>=128 || pthread_mutex_trylock(&pagein_mutex))return;
    if(!pagein_queue && xs_in-xs_out<24u){
        const unsigned before=xs_in;
        for(unsigned d=1;d<=6 && issued<128;++d){
            const int n=xs_next398(k,step,d);
            if(n<0)break;
            PagerEntry* e=pager_entry(XS_FIRST+((uintptr_t)n<<16),0);
            if(!e || e->pinned || e->state!=PG_EVICTED || !xs_publishable(e))break;
            unsigned prev=xs_in;
            xs_warm_push((unsigned)n,now);
            if(xs_in!=prev){
                xs_queue[(xs_in-1)&(XS_WQ-1)].deadline=now+125;
                ++issued;
            }
        }
        if(xs_in!=before){
            __atomic_fetch_add(&xs_offers398,xs_in-before,__ATOMIC_RELAXED);
            if(before==xs_out)pthread_cond_signal(&pagein_wake);
        }
    }
    pthread_mutex_unlock(&pagein_mutex);
}
/* Reconsider at both the scan and disk-write boundaries. A placement
 * hint is allowed to expire even if its slot is reused. */
static int xs_recent_chunk398(uintptr_t chunk){
    if(!xs_adaptive398 || chunk<XS_FIRST || xs_index(chunk)>=XS_N ||
       !__atomic_load_n(&xs_keep_near398,__ATOMIC_RELAXED))return 0;
    const XsRun398 *w=&xs_recent_zones398[xs_index(chunk)>>5];
    return w->valid && xs_recent398(w,(uint32_t)GetTickCount64());
}
