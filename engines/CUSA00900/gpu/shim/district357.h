/* SPDX-License-Identifier: GPL-2.0-or-later
 * Keep transient address shifts inside one dense, frequently reused pool
 * from turning consecutive guest stores into synchronous page restores.
 * Hints only, computed once per launch. No page contents are accessed.
 */
#define XS_NEAR_CAP 6144u
#define XS_NEAR_GROUP 32u
#define XS_DISTRICT 256u
static uint64_t xs_neighbor[XS_N/64];
/* Resident geometry may stop faulting for several launches, so absence
 * from the short list of page returns does not mean it has gone cold.
 * Geometry's independent record is used as evidence of density only. */
#define XS_ZONES (XS_N/XS_DISTRICT)
static unsigned char xs_mesh_zones[XS_ZONES];
static size_t xs_tail_start,xs_tail_end;
static int xs_tail_ok;
static inline int xs_in_tail(size_t n){
    return n>=xs_tail_start && n<xs_tail_end;
}
static inline int xs_tail_reserve(uint64_t usage,uint64_t limit,int urgent){
    return !urgent && usage && usage<limit && limit-usage>=(UINT64_C(544)<<20);
}
static inline int xs_protect_hint(size_t n,int usual,int edge){
    return usual || (edge && xs_in_tail(n));
}
static inline int xs_near(size_t n) {
    return n<XS_N && ((xs_neighbor[n>>6]>>(n&63)) & 1u);
}
static unsigned xs_plan_neighbors(const unsigned char *learned) {
    static uint8_t scores[XS_N/XS_NEAR_GROUP];
    xs_tail_end=xs_tail_start=0;
    memset(scores,0,sizeof(scores));
    memset(xs_neighbor,0,sizeof(xs_neighbor));
    for(size_t n=0;n<XS_N;++n)if(learned[n])++scores[n/XS_NEAR_GROUP];
    /* Strong evidence across several adjacent 16 MiB regions outweighs
     * gaps inside the run. Find a maximal score in linear time. */
    unsigned begin=0,finish=0,start=0,extra=0;
    int best=0,score=0;
    for(unsigned j=0;j<XS_N/XS_DISTRICT;++j){
        int weight=-80;
        for(unsigned k=0;k<XS_DISTRICT/XS_NEAR_GROUP;++k)
            weight+=scores[j*(XS_DISTRICT/XS_NEAR_GROUP)+k];
        score+=weight;
        if(score>best){best=score;begin=start;finish=j+1;}
        if(score<0){score=0;start=j+1;}
    }
    /* Ignore weak matches. Never displace an entry with direct evidence. */
    const unsigned span=finish-begin;
    if(span>=16 && best>=(int)(span*(XS_DISTRICT/2-80))){
        /* A changing working set leaves holes between two densely used
         * sections. Only extend to another sustained cluster within 32
         * districts, not to an isolated address from one return. */
        unsigned confirmed=finish;
        for (unsigned block=finish;block<finish+32 && block<XS_N/XS_DISTRICT;++block) {
            unsigned present=0,recent=0;
            for(unsigned z=0;z<6;++z) {
                unsigned here=0;
                for(unsigned k=0;k<XS_DISTRICT/XS_NEAR_GROUP;++k)
                    here+=scores[(block-z)*(XS_DISTRICT/XS_NEAR_GROUP)+k];
                present+=here;
                if(z==0)recent=here;
            }
            if(present>=6u*112u && recent>=80u)confirmed=block+1;
        }
        for(unsigned block=finish;block<finish+32 && block<XS_ZONES;++block){
            if(xs_mesh_zones[block]<2)continue;
            unsigned candidates=0;
            for(unsigned z=0;z<8;++z)candidates+=xs_mesh_zones[block-z]>=2;
            if(candidates>=4 && confirmed<=block)confirmed=block+1;
        }
        finish=confirmed;
        const size_t end=finish+4<XS_N/XS_DISTRICT?finish+4:XS_N/XS_DISTRICT;
        /* A pool that shifts between sessions can grow by more than one
         * district. Reserve its high-water edge first, within the same cap.
         * At most six districts (96 MiB) get the second pressure threshold. */
        xs_tail_start=(finish-2)*XS_DISTRICT;
        xs_tail_end=end*XS_DISTRICT;
        for(size_t i=finish*XS_DISTRICT;i<end*XS_DISTRICT && extra<XS_NEAR_CAP;++i){
            if(learned[i])continue;
            xs_neighbor[i>>6]|=UINT64_C(1)<<(i&63);
            ++extra;
        }
        for(size_t i=finish*XS_DISTRICT;i>begin*XS_DISTRICT && extra<XS_NEAR_CAP;){
            --i;
            if(learned[i])continue;
            xs_neighbor[i>>6]|=UINT64_C(1)<<(i&63);
            ++extra;
        }
    }
    const unsigned additional=extra+2048u<XS_NEAR_CAP?extra+2048u:XS_NEAR_CAP;
    printf("XsPoolHint start=%u end=%u score=%d hinted=%u\n",begin,finish,best,extra);
    for(unsigned grade=XS_NEAR_GROUP-1;grade>=XS_NEAR_GROUP/2 && extra<additional;--grade){
        for(size_t i=0;i<XS_N/XS_NEAR_GROUP;++i){
            if(scores[i]!=grade || extra+XS_NEAR_GROUP-grade>additional)continue;
            for(unsigned j=0;j<XS_NEAR_GROUP;++j){
                const size_t n=i*XS_NEAR_GROUP+j;
                if(!learned[n] && !xs_near(n)){
                    xs_neighbor[n>>6]|=UINT64_C(1)<<(n&63);
                    ++extra;
                }
            }
        }
    }
    return extra;
}
