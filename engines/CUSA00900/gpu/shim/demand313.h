/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Page-in writer serialized by the pager lock. One frame consumer. */
static uint32_t xs_trips[4096];
static unsigned xs_front,xs_rear;
static void xs_trip(uintptr_t c){
    unsigned n=(unsigned)xs_index(c);
    if(n>=XS_N)return;
    const unsigned start=__atomic_load_n(&xs_front,__ATOMIC_RELAXED);
    if(start-__atomic_load_n(&xs_rear,__ATOMIC_ACQUIRE)>=4096)return;
    xs_trips[start&4095]=n;
    __atomic_store_n(&xs_front,start+1,__ATOMIC_RELEASE);
}
