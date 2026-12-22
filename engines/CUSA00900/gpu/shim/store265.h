/* Called only for a live private backing, after pager_bring_back, under
 * the recursive mapping lock and inside the backing writer epoch. The
 * query is the one the ordinary first-touch loop already performs.
 * A watched page, reserve, cross-page transfer, guard or mapping alias
 * always keeps the original path. */
static inline int xs_plain_label(uintptr_t at,const unsigned char *src,uint64_t n,
                                 const MEMORY_BASIC_INFORMATION* info) {
    if ((n!=4 && n!=8) || (at & (n-1)) || info->State!=MEM_COMMIT ||
        info->Type!=MEM_PRIVATE || info->Protect!=PAGE_READWRITE ||
        at<(uintptr_t)info->BaseAddress || n>info->RegionSize ||
        at-(uintptr_t)info->BaseAddress>info->RegionSize-n)return 0;
    if (n==4) {
        uint32_t x;
        memcpy(&x,src,sizeof(x));
        __atomic_store_n((uint32_t*)at,x,__ATOMIC_RELEASE);
    } else {
        uint64_t x;
        memcpy(&x,src,sizeof(x));
        __atomic_store_n((uint64_t*)at,x,__ATOMIC_RELEASE);
    }
    return 1;
}
