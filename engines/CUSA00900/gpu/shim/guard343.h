/* Only uniformly writable mappings can be attached as one completely
 * initialized 64 KiB view. Keep write-watched chunks resident during
 * ordinary scans. A critical allocation may still reclaim them. */
static inline int xs_hold_watches(const uint8_t *prot,unsigned initial,
                                   int urgent,int critical,int forced) {
    if(urgent || critical || forced)return 0;
    for(unsigned p=0;p<16;++p)
        if((prot[p]?prot[p]:initial)!=2)return 1;
    return 0;
}
