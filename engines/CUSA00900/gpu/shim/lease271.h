/* Private reservations cannot alias a different guest address. The guest
 * mapping generation still covers all table writes. An independent release
 * stamp can invalidate extra reservations on collision but never omit one.
 * Shared views keep the original global release epoch. */
static uint64_t xs_release_tags[16384];
static inline unsigned xs_release_bin(uintptr_t addr){
    return (unsigned)(((addr>>16)^(addr>>30)) & 16383u);
}
static inline uint64_t xs_lease(uintptr_t addr) {
    return __atomic_load_n(xs_release_tags+xs_release_bin(addr),__ATOMIC_ACQUIRE);
}
static inline void xs_forget_private(uintptr_t lo,uintptr_t hi){
    for(uintptr_t p=lo&~(uintptr_t)(PRIVATE_CHUNK-1);p<hi;p+=PRIVATE_CHUNK)
        __atomic_add_fetch(xs_release_tags+xs_release_bin(p),1,__ATOMIC_RELEASE);
}
