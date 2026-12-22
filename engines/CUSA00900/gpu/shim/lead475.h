/* SPDX-License-Identifier: GPL-2.0-or-later
 * A read-only lookahead for pages missing from the compressed mirror.
 * No guest mapping, write, or protection change. Only foreground restores
 * can consume entries. All metadata is protected by the existing pager lock.
 */
#define LEAD475_COUNT 16u
typedef struct {uintptr_t chunk; uint64_t sum; uint32_t slot;} LeadKey475;
static LeadKey475 leadKeys475[LEAD475_COUNT];
static unsigned char leadBytes475[LEAD475_COUNT][PRIVATE_CHUNK];
static unsigned leadNext475, leadOffers475, leadReads475, leadFilled475, leadHits475, leadBad475;
static HANDLE leadEvent475;
static uintptr_t leadChunk475;
static int leadDir475;
static ULONGLONG leadTime475;
static unsigned leadRoom475;
static int leadCandidate475(uintptr_t c,LeadKey475 *k) {
    PagerEntry *e=pager_entry(c,0);
    if(!e || e->state!=PG_EVICTED || e->pinned || e->slot>=pager_sums_capacity)return 0;
    const uint32_t slot=e->slot;
    uint64_t sum=pager_sums[slot];
    if(!sum)return 0;
    if(enabled404 && slot<XS404_SLOTS){
        const Xs404Index *x=&tier404.entries[slot];
        if(xs404_valid(x->bytes) && x->guest==c && x->sector<tier404.count &&
           x->generation && tier404.bank[x->sector].generation==x->generation)return 0;
    }
    for(unsigned i=0;i<LEAD475_COUNT;++i)
        if(leadKeys475[i].sum==sum && leadKeys475[i].chunk==c && leadKeys475[i].slot==slot)return 0;
    *k=(LeadKey475){c,sum,slot};
    return 1;
}
static int leadTake475(uintptr_t c,uint32_t slot,unsigned char *out) {
    if(slot>=pager_sums_capacity || !pager_sums[slot])return 0;
    for(unsigned i=0;i<LEAD475_COUNT;++i){
        LeadKey475 *k=leadKeys475+i;
        if(!k->sum || k->chunk!=c || k->slot!=slot)continue;
        const uint64_t sum=k->sum;
        k->sum=0;
        if(sum!=pager_sums[slot])continue;
        memcpy(out,leadBytes475[i],PRIVATE_CHUNK);
        if(pager_checksum(out)!=sum){__atomic_fetch_add(&leadBad475,1,__ATOMIC_RELAXED);return 0;}
        __atomic_fetch_add(&leadHits475,1,__ATOMIC_RELAXED);return 1;
    }
    return 0;
}
static void leadOffer475(uintptr_t chunk,int step) {
    if(!leadEvent475 || pager_urgent || !xs_predict_on398 ||
       __atomic_load_n(&leadRoom475,__ATOMIC_ACQUIRE)<416)return;
    const int first=!leadChunk475;
    leadChunk475=chunk;leadTime475=GetTickCount64();leadDir475=step;
    __atomic_fetch_add(&leadOffers475,1,__ATOMIC_RELAXED);
    if(first)SetEvent(leadEvent475);
}
static int leadFresh475(ULONGLONG at,ULONGLONG now,unsigned room) {
    return room>=416 && now-at<=80;
}
static int leadPublish475(unsigned i,LeadKey475 k){
    LeadKey475 now;
    if(!leadCandidate475(k.chunk,&now) || now.slot!=k.slot || now.sum!=k.sum)return 0;
    leadKeys475[i]=k;
    __atomic_fetch_add(&leadFilled475,1,__ATOMIC_RELAXED);
    return 1;
}
