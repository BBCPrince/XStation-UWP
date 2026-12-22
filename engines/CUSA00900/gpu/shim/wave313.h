/* SPDX-License-Identifier: GPL-2.0-or-later
 * The fault path publishes indices only. A frame boundary consumer
 * watches demand on recently loaded resources and offers short runs
 * to the existing checksum-verified helper. No wait from this queue. */
#define XS_WAVE_SIZE 32u
#define XS_WAVE_N (XS_N/XS_WAVE_SIZE)
typedef struct {
    uint32_t marked,offered;
    unsigned count;
} XsZone;
static XsZone xs_zones[XS_WAVE_N];
static uint32_t xs_wave_end;
static unsigned xs_wave_groups,xs_wave_eligible,xs_wave_calls,xs_wave_left;
static unsigned xs_wave_admit(unsigned g,uint32_t f,unsigned allowance){
    if(g>=XS_WAVE_N || !allowance)return 0;
    XsZone* z=xs_zones+g;
    if(z->offered && f-z->offered<=180)return 0;
    unsigned hit[XS_WAVE_SIZE];
    unsigned n=0;
    for(unsigned i=0;i<XS_WAVE_SIZE && n<allowance;++i){
        const unsigned k=g*XS_WAVE_SIZE+i;
        PagerEntry* e=pager_entry(XS_FIRST+((uintptr_t)k<<16),0);
        if(e && __atomic_load_n(&e->state,__ATOMIC_ACQUIRE)==PG_EVICTED)hit[n++]=k;
    }
    if(n){
        if(pthread_mutex_trylock(&pagein_mutex)!=0)return 0;
        if(xs_in-xs_out>480u){
            pthread_mutex_unlock(&pagein_mutex);
            return 0;
        }
        const uint32_t now=(uint32_t)GetTickCount64();
        const unsigned before=xs_in;
        for(unsigned k=0;k<n;++k)xs_warm_push(hit[k],now);
        n=xs_in-before;
        if(before==xs_out && n)pthread_cond_signal(&pagein_wake);
        pthread_mutex_unlock(&pagein_mutex);
        xs_wave_eligible+=n;
    }
    z->offered=f;++xs_wave_groups;
    return n;
}
void xs_wave(uint32_t f,unsigned volume,unsigned trace){
    unsigned at=__atomic_load_n(&xs_rear,__ATOMIC_RELAXED);
    const unsigned end=__atomic_load_n(&xs_front,__ATOMIC_ACQUIRE);
    if(volume>=16u*1048576u){
        xs_stream_offer((uint32_t)GetTickCount64(),volume);
        xs_wave_end=f+320u;
        xs_wave_left=864;
    }
    if(end!=at && pager_active && !pager_urgent && xs_wave_left &&
       (int32_t)(xs_wave_end-f)>0){
        /* Two foreground faults in the same 2 MiB run.
         * Favour immediate neighbours. Spread further reads across frames. */
        unsigned candidates[16],n=0;
        while(at!=end && n<16){
            const unsigned id=xs_trips[at++&4095];
            unsigned g=id/XS_WAVE_SIZE;
            XsZone* z=&xs_zones[g];
            if(f-z->marked>12u)z->count=0;
            z->marked=f;
            if(++z->count!=2 && z->count!=8 && z->count!=20)continue;
            candidates[n++]=g;
        }
        if(n){
            ++xs_wave_calls;
            const unsigned cap=xs_wave_left<216u?xs_wave_left:216u;
            unsigned sent=0;
            for(unsigned j=0;j<=6u && sent<cap && !pager_urgent;j++){
                const int step=(j&1)?(int)(j+1)/2:-(int)(j/2);
                for(unsigned i=0;i<n && sent<cap;i++)
                    sent+=xs_wave_admit(candidates[i]+step,f,cap-sent);
            }
            xs_wave_left-=sent;
            if(trace && (sent || end-__atomic_load_n(&xs_rear,__ATOMIC_RELAXED)>=8))
                printf("XsWave f=%u read=%u zones=%u first=%u offer=%u total=%u left=%u\n",
                    f,end-__atomic_load_n(&xs_rear,__ATOMIC_RELAXED),n,candidates[0],sent,xs_wave_eligible,xs_wave_left);
        }
    }
    __atomic_store_n(&xs_rear,end,__ATOMIC_RELEASE);
}
