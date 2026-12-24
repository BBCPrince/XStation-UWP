#include <time.h>
#include <errno.h>
#define ERR(n) ((int32_t)(UINT32_C(0x80020000)|(n)))
/* ---- event flags (libkernel): 64 bits, AND/OR waits, clear on wake ---- */
#define EF_WAITMODE_AND 1
#define EF_WAITMODE_OR 2
#define EF_CLEAR_ALL 0x10
#define EF_CLEAR_PAT 0x20
typedef struct EventFlag {
    pthread_mutex_t lock; pthread_cond_t changed;
    uint64_t bits; uint32_t attr, waiters, generation; int cancelled;
    char name[32];
} EventFlag;
static ABI int32_t ef_create(EventFlag **out, const char *name, uint32_t attr, uint64_t init, const void *param) {
    (void)param;
    if (!out) return ERR(22);
    EventFlag *f=calloc(1,sizeof(*f));
    if (!f) return ERR(12);
    pthread_mutex_init(&f->lock,NULL); pthread_cond_init(&f->changed,NULL);
    f->bits=init; f->attr=attr;
    snprintf(f->name,sizeof(f->name),"%s",name ? name : "");
    *out=f;
    return 0;
}
static ABI int32_t ef_delete(EventFlag *f) {
    if (!f) return ERR(3);
    pthread_mutex_lock(&f->lock);
    f->cancelled=1; ++f->generation;
    pthread_cond_broadcast(&f->changed);
    const int idle=!f->waiters;
    pthread_mutex_unlock(&f->lock);
    if (idle) { pthread_cond_destroy(&f->changed); pthread_mutex_destroy(&f->lock); free(f); }
    return 0; /* a flag deleted under waiters is left allocated (they wake with ECANCELED) */
}
static ABI int32_t ef_set(EventFlag *f, uint64_t bits) {
    if (!f) return ERR(3);
    pthread_mutex_lock(&f->lock);
    f->bits|=bits; ++f->generation;
    pthread_cond_broadcast(&f->changed);
    pthread_mutex_unlock(&f->lock);
    return 0;
}
static ABI int32_t ef_clear(EventFlag *f, uint64_t bits) {
    if (!f) return ERR(3);
    pthread_mutex_lock(&f->lock); f->bits&=bits; pthread_mutex_unlock(&f->lock);
    return 0;
}
static int ef_met(const EventFlag *f, uint64_t pattern, uint32_t mode) {
    return (mode & EF_WAITMODE_AND) ? (f->bits & pattern)==pattern : (f->bits & pattern)!=0;
}
static void ef_take(EventFlag *f, uint64_t pattern, uint32_t mode, uint64_t *result) {
    if (result) *result=f->bits;
    if (mode & EF_CLEAR_ALL) f->bits=0;
    else if (mode & EF_CLEAR_PAT) f->bits&=~pattern;
}
static ABI int32_t ef_wait(EventFlag *f, uint64_t pattern, uint32_t mode, uint64_t *result, uint32_t *timeout_us) {
    if (!f) return ERR(3);
    if (!pattern || !(mode & (EF_WAITMODE_AND|EF_WAITMODE_OR))) return ERR(22);
    struct timespec deadline={0,0};
    if (timeout_us) {
        clock_gettime(CLOCK_REALTIME,&deadline);
        const uint64_t ns=(uint64_t)deadline.tv_nsec+(uint64_t)*timeout_us*1000;
        deadline.tv_sec+=(time_t)(ns/1000000000); deadline.tv_nsec=(long)(ns%1000000000);
    }
    pthread_mutex_lock(&f->lock);
    ++f->waiters;
    int32_t r=0;
    while (!ef_met(f,pattern,mode) && !f->cancelled) {
        if (timeout_us) {
            if (pthread_cond_timedwait(&f->changed,&f->lock,&deadline)==ETIMEDOUT && !ef_met(f,pattern,mode)) { r=ERR(60); break; }
        } else pthread_cond_wait(&f->changed,&f->lock);
    }
    if (!r && f->cancelled) r=ERR(85); /* ECANCELED */
    if (!r) ef_take(f,pattern,mode,result);
    else if (result) *result=f->bits;
    if (timeout_us && r==ERR(60)) *timeout_us=0;
    --f->waiters;
    pthread_mutex_unlock(&f->lock);
    return r;
}
static ABI int32_t ef_poll(EventFlag *f, uint64_t pattern, uint32_t mode, uint64_t *result) {
    if (!f) return ERR(3);
    if (!pattern || !(mode & (EF_WAITMODE_AND|EF_WAITMODE_OR))) return ERR(22);
    pthread_mutex_lock(&f->lock);
    const int met=ef_met(f,pattern,mode);
    if (met) ef_take(f,pattern,mode,result); else if (result) *result=f->bits;
    pthread_mutex_unlock(&f->lock);
    return met ? 0 : ERR(16); /* EBUSY */
}
static ABI int32_t ef_cancel(EventFlag *f, uint64_t bits, int32_t *waiters) {
    if (!f) return ERR(3);
    pthread_mutex_lock(&f->lock);
    if (waiters) *waiters=(int32_t)f->waiters;
    f->bits=bits; ++f->generation;
    pthread_cond_broadcast(&f->changed);
    pthread_mutex_unlock(&f->lock);
    return 0;
}


#undef ERR
 static const RuntimeExport story_events[]={ {"sceKernelCreateEventFlag",ef_create}, {"sceKernelDeleteEventFlag",ef_delete}, {"sceKernelSetEventFlag",ef_set},{"sceKernelClearEventFlag",ef_clear},{"sceKernelWaitEventFlag",ef_wait},{"sceKernelPollEventFlag",ef_poll},{"sceKernelCancelEventFlag",ef_cancel},};
