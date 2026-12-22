/* SPDX-License-Identifier: GPL-2.0-or-later
 * Probe a single band of starts inside a predicted geometry group.
 * No unvalidated sparse reads, page-ins, writes or exported data. Never
 * hold this pointer beyond the existing upload mapping gates. */
static inline uint64_t xs_stamp_band(const unsigned char* src, uint32_t bytes,
                                     uint32_t band, uint64_t wanted) {
    if(!src || bytes<48000 || bytes>=384u*1024 || !wanted ||
       !band || band>65536 || band%16)return UINT64_MAX;
    for(uint32_t i=0;i<band;i+=16)
        if(xs_stamp(src+i,bytes)==wanted)return i;
    return UINT64_MAX;
}
#ifndef XS_TEST_BAND
uint64_t xs_find_mesh_start(uintptr_t a,uint32_t bytes,uint32_t band,uint64_t wanted){
    if(!private_cpu || !private_table_mode || exclusive_depth || !wanted ||
       bytes<48000 || bytes>=384u*1024 || !band || band>65536 || band%16 ||
       a<USER_MIN || a>=USER_MAX || bytes+band>USER_MAX-a ||
       xs_new_mesh.begin || !try_read_lock())return 0;
    uint64_t hit=0;
    if(TryAcquireSRWLockShared(&xs_hint_gate)){
        const uint64_t size=bytes+band;
        xs_mesh_begin(a,size);
        const void* in=xs_mesh_span(a,size);
        if(in){
            const uint64_t d=xs_stamp_band((const unsigned char*)in,bytes,band,wanted);
            if(d<band)hit=a+d;
        }
        xs_mesh_end();
        ReleaseSRWLockShared(&xs_hint_gate);
    }
    read_unlock();
    return hit;
}
#endif
