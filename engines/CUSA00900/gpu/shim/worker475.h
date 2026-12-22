/* SPDX-License-Identifier: GPL-2.0-or-later
 * The worker cannot queue behind a lock while holding a file offset.
 * A superseding request replaces the hint. At most 64 speculative reads/s.
 */
static DWORD WINAPI leadWorker475(void *arg){
    (void)arg;
    ULONGLONG window=0;
    unsigned used=0;
    while(WaitForSingleObjectEx(leadEvent475,INFINITE,FALSE)==WAIT_OBJECT_0){
        pager_take();
        const uintptr_t base=leadChunk475;
        const int step=leadDir475;
        const ULONGLONG at=leadTime475;
        leadChunk475=0;
        pager_give();
        if(!base || !pager_active || pager_urgent || !leadFresh475(at,GetTickCount64(),
              __atomic_load_n(&leadRoom475,__ATOMIC_ACQUIRE)))continue;
        const uint64_t room=xs404_room(pager_app_usage(),pager_limit);
        if(room<416)continue;
        for(unsigned j=1;j<=(step?12u:4u);j++){
            const ULONGLONG now=GetTickCount64();
            if(now-window>=1000){window=now;used=0;}
            if(used>=64 || pager_urgent || !leadFresh475(at,now,(unsigned)room) || !xs_take_warm())break;
            const int offset=step?step*(int)j:(j&1?(int)(j+1)/2:-(int)(j/2));
            const uintptr_t c=base+(uintptr_t)((intptr_t)offset*65536);
            LeadKey475 k;
            if(leadChunk475){pager_give();break;}
            if((c>>21)!=(base>>21) || !leadCandidate475(c,&k)){pager_give();continue;}
            const unsigned i=leadNext475++%LEAD475_COUNT;
            leadKeys475[i].sum=0;
            pager_give();
            OVERLAPPED pos={0};DWORD got=0;
            const uint64_t off=(uint64_t)k.slot*PRIVATE_CHUNK;
            pos.Offset=(DWORD)off;pos.OffsetHigh=(DWORD)(off>>32);
            ++used;
            __atomic_fetch_add(&leadReads475,1,__ATOMIC_RELAXED);
            const uint64_t t=pager_qpc();
            if(!ReadFile(pager_file,leadBytes475[i],(DWORD)PRIVATE_CHUNK,&got,&pos) ||
               got!=PRIVATE_CHUNK || pager_checksum(leadBytes475[i])!=k.sum)break;
            if(!xs_take_warm())break;
            leadPublish475(i,k);
            pager_give();
            if(pager_qpc_us>0 && (pager_qpc()-t)/pager_qpc_us>600)break;
        }
    }
    return 0;
}
static void leadStart475(void){
    if(!xs_predict_on398 || !xs_adaptive398 || pager_ahead)return;
    leadEvent475=CreateEventExW(NULL,NULL,0,EVENT_MODIFY_STATE|SYNCHRONIZE);
    if(!leadEvent475)return;
    HANDLE th=CreateThread(NULL,0,leadWorker475,NULL,0,NULL);
    if(th)CloseHandle(th);
    else {CloseHandle(leadEvent475);leadEvent475=NULL;}
    printf("XsLead475 active=%d cacheKiB=1024 floorMiB=416 maxReads=64\n",leadEvent475!=NULL);
}
