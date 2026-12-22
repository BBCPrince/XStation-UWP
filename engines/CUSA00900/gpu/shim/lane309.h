/* SPDX-License-Identifier: GPL-2.0-or-later
 * Only a single CPU-private write can publish a disjoint read window.
 * The existing writer count goes up before draining the reader lock,
 * and never drops until the window has closed. Global readers, recursive
 * writers and the slow, aliasable views keep their normal exclusion.
 */
static uintptr_t xs_block;
static __thread unsigned xs_lane,xs_stats_lane[4];
static inline int xs_enter_write(uintptr_t at,uint64_t n) {
    if(!n || n>65536u-(at&65535u) || at<65536 ||
       __atomic_load_n(&xs_backing_writers,__ATOMIC_ACQUIRE)!=1)return 0;
    __atomic_store_n(&xs_block,at&~(uintptr_t)65535,__ATOMIC_RELEASE);
    return 1;
}
static inline void xs_leave_write(int done) {
    __atomic_store_n(&xs_block,0,__ATOMIC_RELEASE);
    // On promotion the next operation is a global backing write, so close
    // the window and finish every previously admitted read before it starts.
    if(!done)xs_drain_hints();
}
static inline int xs_outside(uintptr_t at,uint64_t n,uintptr_t low,uintptr_t source,int own,uintptr_t deny){
    return own && low==source && (at&~(uintptr_t)65535)!=deny && n<=65536u-(at&65535u);
}
void xs_lane_frame(unsigned next,unsigned enable,unsigned measure){
    if(measure && !(next&7u) && xs_lane)
        printf("XsLane group=%u other=%u local=%u served=%u fallback=%u\n",next/8-1,
            xs_stats_lane[0],xs_stats_lane[1],xs_stats_lane[2],xs_stats_lane[3]);
    if(!(next&7u))memset(xs_stats_lane,0,sizeof(xs_stats_lane));
    xs_lane=enable;
}
