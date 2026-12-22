// SPDX-License-Identifier: GPL-2.0-or-later
// Bounded feedback for predicted immutable geometry. Never substitutes for
// the live source checks in MeshStore. Alias collisions lose hints only.
enum class Fate : unsigned {Unseen, Queued, Busy, Miss, Ineligible, Conflict,
                            Existing, Rejected, Placed, Consumed, Count};
struct Window {
    struct Mark {
        U at=0,stamp=0;
        unsigned bytes=0,width=0,when=0;
        Fate fate=Fate::Unseen;
        bool Is(const Shape& x)const {
            return at==x.at && stamp==x.stamp && bytes==x.bytes && width==x.width;
        }
    };
    std::vector<Mark> seen=std::vector<Mark>(8192);
    struct Future{Hint h;unsigned due;};
    std::deque<Future> later;
    unsigned repeats=0,dedup=0;
    U borrowed=0;
    Mark& Get(const Shape& x){
        return seen[((x.at^(x.at>>25)^x.Key()^x.stamp)*UINT64_C(0x9e3779b185ebca87))>>51];
    }
    void Set(const Shape& x,unsigned f,Fate fate){
        auto& entry=Get(x);
        entry={x.at,x.stamp,x.bytes,x.width,f,fate};
    }
    bool Post(const Shape& x,unsigned f){
        auto& prior=Get(x);
        if(prior.Is(x) && f-prior.when<96 &&
           (prior.fate==Fate::Queued || prior.fate==Fate::Placed ||
            prior.fate==Fate::Consumed || prior.fate==Fate::Existing ||
            prior.fate==Fate::Busy || prior.fate==Fate::Conflict)){
            ++dedup;return false;
        }
        Set(x,f,Fate::Queued);return true;
    }
    void Defer(Hint h,unsigned frame,Fate fate){
        Set(h.mesh,frame,fate);
        // Sparse data may still be streaming when the first cue arrives.
        // Schedule up to two rechecks. Each retry takes the original gates.
        if(h.tries>=2||frame-h.start>375||later.size()>=1536 ||
           h.mesh.bytes<65536 || (fate!=Fate::Busy && fate!=Fate::Rejected))return;
        ++h.tries;
        later.push_back({h,frame+64});
    }
    void Feed(unsigned f,std::deque<Hint>& todo){
        while(!later.empty() && int32_t(f-later.front().due)>=0 && todo.size()<3072){
            auto h=later.front().h;later.pop_front();
            if(f-h.start>520)continue;
            auto& e=Get(h.mesh);
            if(!e.Is(h.mesh)||(e.fate!=Fate::Busy && e.fate!=Fate::Rejected))continue;
            e.fate=Fate::Queued;e.when=f;
            ++repeats;todo.push_back(h);
        }
    }
    void Report(unsigned f,const std::vector<Shape>& batch){
        U size[unsigned(Fate::Count)]{};
        for(const auto& x:batch){
            auto& e=Get(x);
            const bool matched=e.Is(x)&&f-e.when<=590;
            size[matched?unsigned(e.fate):0]+=x.bytes;
        }
        char line[380];
        auto n=std::snprintf(line,sizeof(line),"XsCoverage f=%u repeats=%u dedup=%u delayed=%u rescued=%llu",f,
                repeats,dedup,unsigned(later.size()),(unsigned long long)(borrowed>>10));
        for(unsigned i=0;i<unsigned(Fate::Count);++i)
            n+=std::snprintf(line+n,sizeof(line)-n," b%u=%u",i,unsigned(size[i]>>10));
        std::puts(line);
    }
};
