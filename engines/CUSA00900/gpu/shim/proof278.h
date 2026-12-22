/* A one-use proof. Only committed, readable private pages which the
 * current thread just successfully protected qualify. The proof must
 * cover the entire mesh; a single missing page uses the normal reader. */
typedef struct {
    uintptr_t begin,next,end;
    uint64_t generation,release;
} XsProtected;
static __thread XsProtected xs_new_mesh;
void xs_mesh_begin(uintptr_t at,uint64_t bytes){
    xs_new_mesh=(XsProtected){0};
    uint64_t gen=__atomic_load_n(&table_generation,__ATOMIC_ACQUIRE);
    if(at<USER_MIN || at>=USER_MAX || bytes<16384 || bytes>USER_MAX-at || (gen&1) || exclusive_depth ||
       !private_cpu || !private_table_mode)return;
    xs_new_mesh=(XsProtected){at,at,at+bytes,gen,__atomic_load_n(&bb_upload_release_epoch,__ATOMIC_ACQUIRE)};
}
static inline void xs_protected_readonly(uintptr_t a,uintptr_t b){
    if(xs_new_mesh.begin && a<=xs_new_mesh.next && xs_new_mesh.next<b)
        xs_new_mesh.next=b;
}
