// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <cstddef>

// One startup warm-up on the game thread. No per-frame tracing.
namespace Trace445 {
struct Buffer {
    char data[24576]{};
    size_t n{};
    void clear() { n=0; data[0]=0; }
    void add(const char* fmt, ...) noexcept {
        if(n>=sizeof(data)-1)return;
        va_list v; va_start(v,fmt);
        int w=std::vsnprintf(data+n,sizeof(data)-n,fmt,v);
        va_end(v);
        if(w>0)n+=size_t(w)<sizeof(data)-n?size_t(w):sizeof(data)-n-1;
        data[n]=0;
    }
};
struct State {
    Buffer log,lastReject;
    char file[96]{},prev[96]{},stageOrigin[8][96]{};
    unsigned seq{},rejects{},mismatches{};
    bool busy{};
    void name(const char* path) noexcept {
        const char* end=path;
        for(const char* q=path;*q;++q) if(*q=='/'||*q=='\\')end=q+1;
        std::snprintf(file,sizeof(file),"%.90s",end);
        for(auto& c:file) if(c && (c<32 || c>126))c='_';
    }
    void begin(unsigned i,const unsigned char* bytes,size_t n) noexcept {
        log.clear(); busy=true;seq=i;
        log.add("XsWarm445 seq=%u file=%s bytes=%zu digest=%016llx prev_ok=%s\n",i,file,n,hash(bytes,n),prev);
    }
    static unsigned long long hash(const void* data,size_t n) noexcept {
        auto p=static_cast<const unsigned char*>(data);
        unsigned long long v=14695981039346656037ull;
        for(size_t i=0;i<n;++i)v=(v^p[i])*1099511628211ull;
        return v;
    }
    void finish(bool ok) noexcept {
        if(ok) std::memcpy(prev,file,sizeof(prev));
        else {lastReject=log;++rejects;}
        busy=false;
    }
    void saveStage(size_t s) noexcept {
        if(s<8)std::memcpy(stageOrigin[s],file,sizeof(file));
    }
    // The scan is read-only and bounded even if cache input is damaged.
    void shader(size_t s,const uint32_t* a,size_t n) noexcept {
        log.add("spv slot=%zu words=%zu digest=%016llx set:binding=",s,n,hash(a,n*sizeof(*a)));
        if(n<5 || a[0]!=0x07230203){log.add("invalid-header\n");return;}
        struct Deco {uint32_t id,set,binding;};
        Deco d[192]; unsigned used=0;bool overflow=false;
        for(size_t i=5;i<n;) {
            uint32_t count=a[i]>>16,op=a[i]&65535;
            if(!count || count>n-i){log.add("invalid-word=%zu ",i);break;}
            if(op==71 && count>=4 && (a[i+2]==33||a[i+2]==34)) {
                unsigned j=0;while(j<used && d[j].id!=a[i+1])++j;
                if(j==192){overflow=true;i+=count;continue;}
                if(j==used)d[used++]={a[i+1],~0u,~0u};
                (a[i+2]==33?d[j].binding:d[j].set)=a[i+3];
            }
            i+=count;
        }
        for(unsigned j=0;j<used;++j)log.add("%u:%u,",d[j].set,d[j].binding);
        log.add("%s\n",overflow?" truncated":"");
    }
    void dump(FILE* f) const noexcept {
        if(!f)return;
        std::fprintf(f,"\nXsWarm445 FAULT current=%s seq=%u rejected=%u mismatches=%u in_entry=%d\n",file,seq,rejects,mismatches,int(busy));
        if(lastReject.n)std::fprintf(f,"previous rejected entry\n%s\n",lastReject.data);
        std::fprintf(f,"active entry\n%s\nXsWarm445 END truncated=%d\n",log.data,int(log.n==sizeof(log.data)-1));
        std::fflush(f);
    }
};
extern thread_local State t;
}
