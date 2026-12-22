/* Cut the interval during which ordinary, unrelated upload readers
 * are excluded. A resident private label needs only one aligned store.
 * Table lock (recursive Windows mode only) prevents map/protection changes
 * and pager sweep. The reader lock serializes existing upload memcpys with
 * the store. Check residency without unpaging, protecting or allocating.
 * Every miss runs the existing writer transaction in its entirety. */
static inline int xs_resident_label(uintptr_t at,const void *data,uint64_t size){
    if((size!=4 && size!=8) || (at&(size-1)) || at>UINTPTR_MAX-size ||
       private_touch_page!=4096 || !private_cpu || private_direct!=1 ||
       exclusive_depth || !private_table_mode)return 0;
    uint64_t tmp=0;
    memcpy(&tmp,data,size); /* no source load inside the reader gate */
    const size_t i=vma_index(at);
    if(i>=vma_count || vmas[i].start>at || vmas[i].kind==KIND_RESERVED || vmas[i].end<at+size)return 0;
    const size_t r=region_index(at);
    if(r>=region_count || regions[r].start>at || regions[r].end<at+size || regions[r].mapped!=2)return 0;
    if(pager_active){
        const PagerEntry *e=pager_entry(at&~(uintptr_t)(PRIVATE_CHUNK-1),0);
        if(e && __atomic_load_n(&e->state,__ATOMIC_ACQUIRE))return 0;
    }
    MEMORY_BASIC_INFORMATION info;
    if(!VirtualQuery((void*)(at&~(uintptr_t)4095),&info,sizeof(info)) ||
       info.State!=MEM_COMMIT || info.Protect!=PAGE_READWRITE || info.Type!=MEM_PRIVATE)return 0;
    AcquireSRWLockExclusive(&xs_hint_gate);
    int written=xs_plain_label(at,(const unsigned char *)&tmp,size,&info);
    ReleaseSRWLockExclusive(&xs_hint_gate);
    if(written)_InterlockedIncrement64(&private_direct_writes);
    return written;
}
