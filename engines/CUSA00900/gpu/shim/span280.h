/* Validate a single sparse read with the same mapping rules as
 * xs_finish_backing. CPU-owned 64 KiB blocks are often already watched
 * at the shared boundary, so they will not create a new protection proof.
 * Never pass a guest GPU view to the helper. Only private, readable host
 * pages or the uninterrupted physical backing allocation can qualify.
 * Called under upload_read_lock and joined before read_unlock. */
static __thread uint64_t xs_mesh_probes[12];
void xs_mesh_reasons(uint64_t *p){
    memcpy(p,xs_mesh_probes,sizeof(xs_mesh_probes));memset(xs_mesh_probes,0,sizeof(xs_mesh_probes));
}
static inline const void *xs_mesh_span(uintptr_t at, uint64_t size){
    const XsProtected p=xs_new_mesh;
    if(!p.begin || at!=p.begin || p.end-at!=size)return NULL;
    xs_mesh_probes[0]+=size;
    if(exclusive_depth || p.generation!=__atomic_load_n(&table_generation,__ATOMIC_ACQUIRE) ||
       p.release!=__atomic_load_n(&bb_upload_release_epoch,__ATOMIC_ACQUIRE)){
        xs_mesh_probes[1]+=size;return NULL;
    }
    const size_t i=vma_index(at);
    if(i>=vma_count || vmas[i].start>at || vmas[i].end<p.end || vmas[i].kind==KIND_RESERVED){
        xs_mesh_probes[2]+=size;return NULL;
    }
    size_t r=region_index(at);
    if(r>=region_count || !regions[r].mapped){xs_mesh_probes[3]+=size;return NULL;}
    const int own=regions[r].mapped;
    for(uintptr_t c=at;c<p.end;++r){
        if(r>=region_count || regions[r].start>c || regions[r].end<=c || regions[r].mapped!=own){
            xs_mesh_probes[3]+=size;return NULL;
        }
        c=regions[r].end;
    }
    if(own==2 && pager_active){
        for(uintptr_t c=at&~(uintptr_t)(PRIVATE_CHUNK-1);c<p.end;c+=PRIVATE_CHUNK){
            const PagerEntry* e=pager_entry(c,0);
            if(e && __atomic_load_n(&e->state,__ATOMIC_ACQUIRE)){xs_mesh_probes[4]+=size;return NULL;}
        }
    }
    const unsigned char* base=own==2?(const unsigned char*)at:backing_base+vmas[i].phys+(at-vmas[i].start);
    for(uint64_t off=0;off<size;){
        MEMORY_BASIC_INFORMATION info;
        const uintptr_t start=(uintptr_t)(base+off);
        if(!VirtualQuery(base+off,&info,sizeof(info)) || info.State!=MEM_COMMIT ||
           (info.Protect&(PAGE_GUARD|PAGE_NOACCESS)) ||
           !(info.Protect&(PAGE_READONLY|PAGE_READWRITE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE))){
            xs_mesh_probes[5]+=size;return NULL;
        }
        const uintptr_t end=(uintptr_t)info.BaseAddress+info.RegionSize;
        if(end<=start){xs_mesh_probes[6]+=size;return NULL;}
        off+=end-start;
    }
    xs_mesh_probes[own==2?7:8]+=size;
    xs_new_mesh.begin=0;
    return base;
}
