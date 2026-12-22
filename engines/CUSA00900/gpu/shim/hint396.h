/* SPDX-License-Identifier: GPL-2.0-or-later
 * Cache ages refer to direct memory offsets, even after an address move.
 * ONLY advisory indices use this lookup. Page slots, protection, checksums,
 * allocation and guest addresses always keep their real virtual addresses.
 * Identity is the fallback for any unsupported or partly unmapped page.
 */
#pragma once
static uint32_t xs_heat_offsets[XS_N];
static unsigned xs_heat_moved;
static inline size_t xs_history_index(size_t raw) {
    if(raw>=XS_N || !__atomic_load_n(&xs_heat_moved,__ATOMIC_RELAXED))return raw;
    const uint32_t key=__atomic_load_n(&xs_heat_offsets[raw],__ATOMIC_RELAXED);
    return key ? (size_t)(key-1) : raw;
}
static inline uintptr_t xs_history_at(uintptr_t chunk) {
    const size_t raw=(size_t)((chunk-XS_FIRST)>>16);
    if(raw>=XS_N || !__atomic_load_n(&xs_heat_moved,__ATOMIC_RELAXED))return chunk;
    const uint32_t key=__atomic_load_n(&xs_heat_offsets[raw],__ATOMIC_RELAXED);
    if(!key)return chunk;
    return XS_FIRST+(((uintptr_t)key-1)<<16)+(chunk&65535u);
}
static void xs_history_drop(uintptr_t at,uintptr_t end) {
    const uintptr_t last=XS_FIRST+((uint64_t)XS_N<<16);
    if(!__atomic_load_n(&xs_heat_moved,__ATOMIC_RELAXED) || at>=end ||
       end<=XS_FIRST || at>=last)return;
    const size_t begin=at<=XS_FIRST ? 0 : (size_t)((at-XS_FIRST)>>16);
    const size_t stop=end>=last ? XS_N : (size_t)((end-XS_FIRST+65535)>>16);
    for(size_t i=begin;i<stop;++i)__atomic_store_n(&xs_heat_offsets[i],0,__ATOMIC_RELAXED);
}
static void xs_history_map(uintptr_t at,uint64_t bytes,uint64_t phys) {
    const uint64_t span=(uint64_t)XS_N<<16;
    if(at<XS_FIRST || at-XS_FIRST>=span || phys>=span || bytes>span-phys ||
       bytes>span-(at-XS_FIRST) || !bytes || ((at|bytes|phys)&65535))return;
    if(at-XS_FIRST==phys && !__atomic_load_n(&xs_heat_moved,__ATOMIC_RELAXED))return;
    const size_t first=(size_t)((at-XS_FIRST)>>16);
    const uint32_t base=(uint32_t)(phys>>16);
    for(uint32_t i=0;i<(bytes>>16);++i){
        __atomic_store_n(&xs_heat_offsets[first+i],first==base ? 0u : base+i+1,__ATOMIC_RELAXED);
    }
    __atomic_store_n(&xs_heat_moved,1,__ATOMIC_RELAXED);
}
