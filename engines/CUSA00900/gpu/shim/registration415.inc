// Bloodborne 1.09. Each FLVER resource is finalized by the same GPU buffer builder.
// Preserve its return and only inspect the completed descriptor while owned by its caller.
using Finish415=bool(PORTS_SYSV *)(const u8*,const u8*);
static u8* extra412=nullptr;
template<typename T> T Read415(const u8* p){
    T v;std::memcpy(&v,p,sizeof(v));return v;
}
bool PORTS_SYSV Record415(const u8* object,const u8* context){
    const bool ok=reinterpret_cast<Finish415>(g_image+0x21cf1c0)(object,context);
    ++Reg411::calls;
    if(!ok || !object || !context)return ok;
    const auto* meta=Read415<const u8*>(context);
    const auto* resource=Read415<const u8*>(object+0xf0);
    if(!meta || !resource || !runtime_memory_is_mapped(reinterpret_cast<uintptr_t>(meta),128)
        || !runtime_memory_is_mapped(reinterpret_cast<uintptr_t>(resource),0x30))return ok;
    if(!std::memcmp(meta,"FLVER",5))++Reg411::files;
    const auto id=Reg411::Identify(meta);
    if(id<Load407::count){
        ++Reg411::found;
        const unsigned skip=Read415<unsigned>(meta+12),bytes=Read415<unsigned>(meta+16);
        const unsigned allocated=Read415<unsigned>(resource+0x2c);
        const u64 dst=Read415<u64>(resource+0x20);
        Reg411::Publish(id,reinterpret_cast<uintptr_t>(meta),
            allocated>=bytes && allocated-bytes<=3 ? dst:0,skip,bytes);
    }
    return ok;
}
bool Install411(){
    constexpr u64 sites[]={0x1d66706,0x21cf152,0x21cf4c9};
    constexpr u8 sig[][18]={
        {0x48,0x89,0xdf,0x4c,0x89,0xfe,0xe8,0xb5,0x8a,0x46,0x0,0x84,0xc0,0x74,0x3d,0x48,0x8d,0xbb},
        {0x48,0x89,0xdf,0x4c,0x89,0xfe,0xe8,0x69,0x0,0x0,0x0,0x84,0xc0,0x74,0x3d,0x48,0x8d,0xbb},
        {0x4c,0x89,0xf7,0x4c,0x89,0xe6,0xe8,0xf2,0xfc,0xff,0xff,0x49,0x8d,0xbe,0xf8,0x0,0x0,0x0}};
    constexpr u8 alloc[]={0xe8,0x3e,0x69,0xf9,0xff,0x85,0xc0};
    constexpr u8 output[]={0x48,0x89,0x50,0x20,0x48,0x89,0x48,0x18};
    if(!CheckSites() || !extra412 || !Matches(0x21cf2cd,alloc,sizeof alloc)
       || !Matches(0x2165e92,output,sizeof output))return false;
    std::int32_t delta[3]{};
    for(unsigned i=0;i<3;++i){
        if(!Matches(sites[i]-6,sig[i],18))return false;
        auto rel=std::int64_t(reinterpret_cast<uintptr_t>(extra412))-std::int64_t(reinterpret_cast<uintptr_t>(g_image+sites[i]+5));
        if(rel<INT32_MIN || rel>INT32_MAX)return false;
        delta[i]=std::int32_t(rel);
    }
    for(unsigned i=0;i<3;++i){
        std::memcpy(g_image+sites[i]+1,&delta[i],4);
        FlushInstructionCache(GetCurrentProcess(),g_image+sites[i],5);
    }
    return true;
}
