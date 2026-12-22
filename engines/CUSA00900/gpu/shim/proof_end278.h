/* Called within the runtime's read lock. No asynchronous pointers escape
 * it. An intervening vma change, release, eviction or promotion cancels
 * the proof and uses the sparse backing view instead. */
extern void xs_mesh_move(void* out,const void* in,size_t size);
static inline int xs_mesh_ready(uintptr_t address,uint64_t size){
    const XsProtected p=xs_new_mesh;
    if(!p.begin || address!=p.begin || p.next<p.end || p.end-address!=size ||
       exclusive_depth || p.generation!=__atomic_load_n(&table_generation,__ATOMIC_ACQUIRE) ||
       p.release!=__atomic_load_n(&bb_upload_release_epoch,__ATOMIC_ACQUIRE))return 0;
    if(pager_active){
        for(uintptr_t c=address&~(uintptr_t)(PRIVATE_CHUNK-1);c<p.end;c+=PRIVATE_CHUNK){
            const PagerEntry* e=pager_entry(c,0);
            if(e && __atomic_load_n(&e->state,__ATOMIC_ACQUIRE))return 0;
        }
    }
    xs_new_mesh.begin=0;
    return 1;
}
void xs_mesh_end(void){xs_new_mesh.begin=0;}
