/* SPDX-License-Identifier: GPL-2.0-or-later
 * A weak identity hint for geometry. Never used to validate a real draw.
 * Called only after validating the whole source span, excluding holes,
 * GPU-only views, uncommitted and inaccessible regions. */
static inline uint64_t xs_stamp(const void *src,size_t bytes){
    if(!src || bytes<16384)return 0;
    const unsigned char* p=(const unsigned char*)src;
    uint64_t h=UINT64_C(0x9e3779b185ebca87)^bytes,bits=0;
    for(unsigned j=0;j<4;j++){
        const size_t at=(bytes-16)*j/3;
        uint64_t u,v;
        memcpy(&u,p+at,8);
        memcpy(&v,p+at+8,8);
        bits|=u|v;
        h=(h^u)*UINT64_C(0xd6e8feb86659fd93);
        h=(h^(h>>27)^v)*UINT64_C(0x9e3779b185ebca87);
    }
    return bits?h:0;
}
static __thread uint64_t xs_witness;
void xs_stamp_clear(void){xs_witness=0;}
uint64_t xs_stamp_get(void){return xs_witness;}
/* The caller checks GPU ownership. Take both gates in the existing
 * order, never waiting to inspect a prediction. VirtualQuery and the
 * private table guard the read, and no guest pointer is retained. */
uint64_t xs_stamp_probe(uintptr_t a,uint64_t size){
    if(!private_cpu || !private_table_mode || exclusive_depth ||
       size<16384 || size>4194304 || a<USER_MIN || a>=USER_MAX ||
       size>USER_MAX-a || xs_new_mesh.begin || !try_read_lock())return 0;
    uint64_t h=0;
    if(TryAcquireSRWLockShared(&xs_hint_gate)){
        xs_mesh_begin(a,size);
        const void* in=xs_mesh_span(a,size);
        if(in)h=xs_stamp(in,size);
        xs_mesh_end();
        ReleaseSRWLockShared(&xs_hint_gate);
    }
    read_unlock();
    return h;
}
