/* A sweep is a reversible test for cold pages. The choice to write
 * them back is made seconds later, with the current pressure reading. */
static inline int xs_look_after(uint64_t usage,uint64_t limit,int urgent){
    return !urgent && usage && usage<limit &&
        limit-usage>=(UINT64_C(700)<<20);
}
static unsigned xs_cancel_count, xs_regular_evictions, xs_evicted_hint;
