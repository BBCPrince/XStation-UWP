/* A replacement may be read by another core as soon as its protection
 * permits a load. Populate an unrelated view before replacing the placeholder.
 * The pager lock serializes this path and ownership of the backing slot. */
static unsigned xs_map_ready, xs_map_demand, xs_map_mixed, xs_map_fail;
static int xs_map_disabled;
/* Count resident section views, not lifetime page-ins. Demand restores past
 * the cap use private pages. Speculative restores wait for available space. */
enum { XS_VIEW_MAX = 6144 }; /* 384 MiB of 64 KiB sections */
static volatile LONG xs_live_views;
static void xs_release_view(void) {
    _InterlockedDecrement(&xs_live_views);
}
/* All readers hold the pager lock. Avoid creating temporary sections during
 * pressure. Demand restores still have the protected private-memory path. */
static ULONGLONG xs_view_resume;
static void xs_pause_views(void) {
    xs_view_resume=GetTickCount64()+1000;
}
static int xs_publishable(const PagerEntry *e) {
    if(xs_live_views>=XS_VIEW_MAX)return 0;
    if(xs_view_resume && GetTickCount64()<xs_view_resume)return 0;
    for(unsigned p=0;p<16;++p)
        if((e->prot[p]?e->prot[p]:e->init)!=2) return 0;
    return 1;
}
static int xs_map_error(const char *stage,DWORD err) {
    if(pager_resource_pressure(err))xs_pause_views();
    if(err==ERROR_NOT_SUPPORTED || err==ERROR_CALL_NOT_IMPLEMENTED ||
       err==ERROR_ACCESS_DENIED || err==ERROR_INVALID_PARAMETER)xs_map_disabled=1;
    if(++xs_map_fail<=3 || !(xs_map_fail&1023))
        fprintf(stderr,"XsPublish failed stage=%s code=%lu disabled=%d fails=%u\n",
                stage,(unsigned long)err,xs_map_disabled,xs_map_fail);
    return 0;
}
static int xs_place(uintptr_t chunk,const void *bytes,int warm) {
    if(xs_map_disabled)return 0;
    HANDLE process=GetCurrentProcess();
    HANDLE page=CreateFileMapping2(INVALID_HANDLE_VALUE,NULL,FILE_MAP_READ|FILE_MAP_WRITE,
        PAGE_READWRITE,SEC_COMMIT,PRIVATE_CHUNK,NULL,NULL,0);
    if(!page)return xs_map_error("create",GetLastError());
    void *tmp=MapViewOfFile3(page,process,NULL,0,PRIVATE_CHUNK,0,PAGE_READWRITE,NULL,0);
    if(!tmp) {
        const DWORD err=GetLastError();
        CloseHandle(page);
        return xs_map_error("fill",err);
    }
    memcpy(tmp,bytes,PRIVATE_CHUNK);
    MemoryBarrier();
    if(memcmp(tmp,bytes,PRIVATE_CHUNK))win_fail("pager: verifying prepared page",chunk,PRIVATE_CHUNK);
    void *at=MapViewOfFile3(page,process,(void*)chunk,0,PRIVATE_CHUNK,
                            MEM_REPLACE_PLACEHOLDER,PAGE_READWRITE,NULL,0);
    const DWORD error=at?ERROR_SUCCESS:GetLastError();
    if(!UnmapViewOfFile2(process,tmp,0))win_fail("pager: detaching temporary page",chunk,PRIVATE_CHUNK);
    CloseHandle(page);
    if(!at)return xs_map_error("install",error);
    if(at!=(void*)chunk)win_fail("pager: misplaced ready page",chunk,PRIVATE_CHUNK);
    _InterlockedIncrement(&xs_live_views);
    _InterlockedExchangeAdd64(&pager_views,1);
    if(warm)++xs_map_ready; else ++xs_map_demand;
    return 1;
}
static void xs_publish_stats(void) {
    unsigned total=xs_map_ready+xs_map_demand+xs_map_mixed;
    if(total==1 || !(total&1023))
        fprintf(stderr,"XsPublish ready=%u demand=%u protected=%u failed=%u live=%ld cap=%d\n",
                xs_map_ready,xs_map_demand,xs_map_mixed,xs_map_fail,xs_live_views,XS_VIEW_MAX);
}
