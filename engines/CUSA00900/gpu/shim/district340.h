// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
namespace XsDistrict {
using U=std::uint64_t;
struct Mask {
    U bits[4]{};
    bool Include(U at,U bytes) {
        if(!at || !bytes || bytes-1>~U(0)-at)return false;
        // Bit aliases are allowed. They can only cause a normal cache miss.
        const U lo=at>>20,hi=(at+bytes-1)>>20;
        if(hi-lo>=64)return false;
        for(U n=lo;n<=hi;++n){
            const unsigned i=unsigned((n*UINT64_C(0x9e3779b97f4a7c15))>>56);
            bits[i>>6]|=U(1)<<(i&63);
        }
        return true;
    }
    void Merge(const Mask& m){for(unsigned i=0;i<4;++i)bits[i]|=m.bits[i];}
    bool Intersects(const Mask& m)const{
        return ((bits[0]&m.bits[0])|(bits[1]&m.bits[1])|
                (bits[2]&m.bits[2])|(bits[3]&m.bits[3]))!=0;
    }
};
struct Entry { U key=0,seq=0;Mask pages{}; };
struct Journal {
    static constexpr unsigned Cap=128;
    const void* owner=nullptr;
    U tail=0,since=0;
    Mask data[Cap]{};
    struct Memo { U tail=0,start=0;Mask pages{}; };
    Memo memo[64]{};
    void Add(const void* who,U seq,U at,U bytes){
        if(who!=owner || tail+1!=seq || !seq){
            owner=who;since=seq?seq-1:0;
            for(auto& q:memo)q.tail=0;
        }
        tail=seq;
        auto& event=data[seq%Cap];
        event={};
        if(!event.Include(at,bytes))since=seq;
    }
    bool Skippable(const void* who,U seq,U label,const Entry& e,U key){
        if(who!=owner || seq!=tail || label!=e.seq || key!=e.key || !key ||
           label>=seq || label<since || seq-label>Cap)return false;
        auto& q=memo[label%64];
        if(q.tail!=seq || q.start!=label){
            q.start=label;q.tail=seq;
            q.pages=data[seq%Cap];
            for(U i=seq-1;i>label;--i)q.pages.Merge(data[i%Cap]);
        }
        return !e.pages.Intersects(q.pages);
    }
};
// The same thread must have seen every change since the entry was stored.
// A foreign event, a hole, an unrepresentable range or a wrapped history
// rejects all entries that might be affected.
inline thread_local constinit Journal mutations{};
// SPDX-License-Identifier: GPL-2.0-or-later
// Cross-thread history of registrations, including registration during GC.
// The lock protects only the history itself. No renderer call while held.
struct Changes {
    static constexpr unsigned Limit=512;
    struct Event {const void* owner=nullptr; U generation=0; Mask mask{};};
    std::mutex lock;
    Event ring[Limit]{};
    void Add(const void* owner,U n,U at,U bytes){
        Mask pages{};
        const bool ok=n && pages.Include(at,bytes);
        const std::lock_guard<std::mutex> held(lock);
        ring[n%Limit]=Event{owner,ok?n:0,pages};
    }
    bool Read(const void* owner,U start,U stop,Mask& out){
        if(start>=stop || stop-start>Limit)return false;
        Mask pages{};
        const std::lock_guard<std::mutex> held(lock);
        // Each position must be published for this texture cache and the
        // exact generation requested. Missing or recycled events fail closed.
        for(U i=stop;i>start;--i){
            const auto& e=ring[i%Limit];
            if(e.owner!=owner || e.generation!=i)return false;
            pages.Merge(e.mask);
        }
        out=pages;
        return true;
    }
};
inline Changes changes;
struct Survey {
    struct Snapshot { const void* owner{}; U first{},last{}; bool ok{}; Mask pages{}; };
    Snapshot recent[64]{};
    U tested{},missing{},empty{},expired{},local{},shared{},collide{},gaps{},fetched{},ok{},longest{},checked{},mismatch{};
    bool rescued{};
    bool Check(const void* who,U seq,U label,const Entry& e,U key){
        rescued=false;++tested;
        if(!e.key){++empty;return false;}
        if(e.key!=key || e.seq!=label || !key || seq<=label){++missing;return false;}
        if(seq-label>longest)longest=seq-label;
        if(mutations.Skippable(who,seq,label,e,key)){++local;return true;}
        if(seq-label>Changes::Limit){++expired;return false;}
        if(who!=mutations.owner || seq!=mutations.tail || label<mutations.since)++gaps;
        auto& r=recent[label%64];
        if(r.first!=label || r.last!=seq || r.owner!=who){
            r={who,label,seq};
            ++fetched;
            r.ok=changes.Read(who,label,seq,r.pages);
        }
        if(!r.ok){++shared;return false;}
        if(e.pages.Intersects(r.pages)){++collide;return false;}
        ++ok;
        rescued=true;
        return true;
    }
    void Report(unsigned group){
        using W=unsigned long long;
        std::printf("XsBook group=%u tried=%llu empty=%llu missing=%llu stale=%llu local=%llu span=%llu gaps=%llu reads=%llu fail=%llu collide=%llu pass=%llu check=%llu bad=%llu\n",
            group,W(tested),W(empty),W(missing),W(expired),W(local),W(longest),W(gaps),W(fetched),W(shared),W(collide),W(ok),W(checked),W(mismatch));
    }
};
inline thread_local constinit Survey audit{};

struct Table {
    const void* owner=nullptr;
    static constexpr unsigned Slots=32768;
    std::unique_ptr<Entry[]> entries;
    unsigned tested=0,eligible=0,verified=0,bad=0,reused=0,stored=0,stale=0;
    bool disabled=false;
    const void* checking=nullptr;
    unsigned last=~0u;
    void Put(const void* who,unsigned bucket,U key,U seq,Mask mask,bool ok) {
        if(bucket>=Slots)return;
        if(owner!=who || !entries){entries.reset(new Entry[Slots]{});owner=who;}
        entries[bucket]=ok?Entry{key,seq,mask}:Entry{};
        stored+=ok;
    }
    bool Want(const void* who,unsigned bucket,U key,U label,U current) {
        if(disabled || who!=owner || bucket>=Slots || !entries)return false;
        ++tested;
        if(!audit.Check(who,current,label,entries[bucket],key))return false;
        ++eligible;
        return true;
    }
    void Check(bool ok){
        if(audit.rescued){++audit.checked;if(!ok)++audit.mismatch;}
        ++verified;
        if(!ok){
            if(!bad++)std::puts("XsRegion verification difference; returning to the full lookup");
            disabled=true;
        }
    }
    void Show(unsigned group){
        audit.Report(group);
        std::printf("XsRegion group=%u tested=%u eligible=%u verified=%u bad=%u reused=%u stored=%u stale=%u\n",
            group,tested,eligible,verified,bad,reused,stored,stale);
    }
};
inline Table& Local(){static thread_local Table t;return t;}
}
