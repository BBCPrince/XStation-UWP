/* The address cache belongs to the constant uploader. Never save data or
 * infer permission from a neighboring chunk. Cache entries are clipped by
 * mapping, region, chunk, committed extent and current generation. */
static __thread UploadHint xs_spans[1024],xs_extra[1024];
static __thread uint64_t xs_reasons[12];
static inline UploadHint *xs_slot(uintptr_t a){
    /* High bits distinguish the two major virtual address windows. */
    return &xs_spans[((a>>16)^(a>>26)^(a>>36))&1023u];
}
static inline UploadHint *xs_second(uintptr_t at){
    uint32_t x=(uint32_t)(at>>16)*2654435761u;
    return &xs_extra[(x>>22)&1023u];
}
static inline void xs_remember(UploadHint h){
    if(h.is_private)h.epoch=xs_lease(h.lo);
    UploadHint* e=xs_slot(h.lo);
    /* An overlapping subrange must not shorten an existing validated run. */
    if (e->lo<=h.lo && e->hi>=h.hi && e->generation==h.generation &&
        e->epoch==h.epoch && e->is_private==h.is_private &&
        e->source+(h.lo-e->lo)==h.source) return;
    if(e->hi && (e->lo>>16)!=(h.lo>>16))*xs_second(e->lo)=*e;
    *e=h;
}
static inline int xs_current(const UploadHint* h,uintptr_t at, uint64_t n,uint64_t gen,uint64_t epoch){
    return at>=h->lo && at<h->hi && n<=h->hi-at && h->generation==gen &&
           h->epoch==(h->is_private?xs_lease(at):epoch);
}
static inline const unsigned char* xs_first(uintptr_t at,uint64_t n,uint64_t gen,uint64_t epoch,uintptr_t deny){
    const UploadHint *h=xs_slot(at);
    if (!xs_current(h,at,n,gen,epoch)){
        const UploadHint* alt=xs_second(at);
        if(xs_current(alt,at,n,gen,epoch))h=alt;
        else {
        const UploadHint* p=upload_hint(at);
        if (at<p->lo || at>=p->hi || n>p->hi-at || p->generation!=gen || p->epoch!=epoch) {
            if ((h->lo>>16)!=(at>>16))++xs_reasons[0];
            else if(h->generation!=gen)++xs_reasons[1];
            else if(h->epoch!=(h->is_private?xs_lease(at):epoch))++xs_reasons[2];
            else ++xs_reasons[3];
            return NULL;
        }
        h=p;
        }
    }
    if(deny && !xs_outside(at,n,h->lo,h->source,h->is_private,deny))return NULL;
    if(h->is_private && pager_active){
        const PagerEntry* e=pager_entry(at&~(uintptr_t)(PRIVATE_CHUNK-1),0);
        if(e && __atomic_load_n(&e->state,__ATOMIC_ACQUIRE)){
            ++xs_reasons[4];return NULL;
        }
    }
    return (const unsigned char*)(h->source+(at-h->lo));
}
static inline int xs_clip_book(uintptr_t at,void *out,uint64_t size,uintptr_t deny,XsBook* book,uint64_t* offset){
    const uint64_t gen=__atomic_load_n(&table_generation,__ATOMIC_ACQUIRE);
    const uint64_t epoch=__atomic_load_n(&bb_upload_release_epoch,__ATOMIC_ACQUIRE);
    if((gen&1) || !size || size>16384 || at>UINTPTR_MAX-size)return 0;
    const uint64_t left=PRIVATE_CHUNK-(at&(PRIVATE_CHUNK-1));
    const unsigned char* p=xs_first(at,left>=size?size:left,gen,epoch,deny);
    if(!p)return 0;
    if(left>=size){xs_borrow(book,at,p,(unsigned)size,out,offset);return 1;}
    /* At most two chunks, both validated before touching the destination.
     * The second need not be contiguous in host backing memory. */
    const unsigned char* q=xs_first(at+left,size-left,gen,epoch,deny);
    if(!q)return 0;
    memcpy(out,p,left);memcpy((unsigned char*)out+left,q,size-left);
    ++xs_reasons[5];
    return 1;
}
static inline int xs_clipped(uintptr_t at,void *out,uint64_t size){
    return xs_clip_book(at,out,size,0,NULL,NULL);
}
