// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// In XsForecast. A large geometry allocation can move relative to the
// smaller meshes which came before it. Find a candidate displacement for
// one dense group. Only locations, sizes, and sampled fingerprints survive
// the call. They are hints. All transfers still go through the ordinary
// mapping, ownership, stamp, watch and fence validation.
struct Relocate {
    static constexpr U limit=U(1)<<40;
    static constexpr unsigned band=65536,steps=192;
    std::array<Shape,192> picks{};
    Shape anchor{};
    U score=0,placed=0,used=0,elapsed=0,maximum=0;
    unsigned count=0,first=0,step=0,attempts=0,found=0,empty=0,offers=0,groups=0;
    bool valid=false;
    void Stop()noexcept{count=0;step=steps;}
    static bool Shift(Shape& s,int64_t amount)noexcept{
        if(!s.Valid() || !s.stamp || s.at>=limit || amount<-(int64_t)limit ||
           amount>(int64_t)limit || amount%16)return false;
        auto moved=int64_t(s.at)+amount;
        if(moved<65536 || U(moved)>limit-s.bytes)return false;
        s.at=U(moved);return true;
    }
    // Only a strong prediction (ten distinct pieces) can start a search.
    // Give the other cue lists a few frames to offer a larger region.
    void Consider(const Pattern& p,const Vote& vote,unsigned frame) {
        if(vote.count!=10 || p.targets.size()<22 || p.targets.size()>512)return;
        if(valid && frame-first<580 && (frame-first>12 || step))return;
        std::array<Shape,512> temp;
        unsigned n=0;
        for(const auto& s:p.targets){
            if(!s.stamp || !s.Valid() || s.at+2*MiB<vote.hi || s.at>vote.hi+64*MiB)continue;
            temp[n++]=s;
        }
        if(n<22)return;
        std::sort(temp.begin(),temp.begin()+n,[](auto& x,auto& y){return x.at<y.at;});
        for(unsigned i=0;i<n;){
            unsigned end=i;
            U bytes=0,hi=temp[i].at;
            while(end<n && temp[end].at<=hi+2*MiB){
                hi=std::max(hi,temp[end].at+temp[end].bytes);
                bytes+=temp[end++].bytes;
            }
            auto begin=i;i=end;
            if(end-begin<22 || temp[begin].at>vote.hi+28*MiB ||
               bytes<10*MiB || bytes>80*MiB || (valid && frame-first<580 && bytes<=score))continue;
            const U center=(temp[begin].at+temp[end-1].at)/2;
            U best=limit;Shape key{};
            for(unsigned k=begin;k<end;++k){
                const auto& x=temp[k];
                if(x.width || x.bytes<48000 || x.bytes>=384*1024)continue;
                auto d=std::max(center,x.at)-std::min(center,x.at);
                if(d<best){best=d;key=x;}
            }
            if(!Shift(key,vote.d))continue;
            if(!valid || frame-first>=580){first=frame;++groups;}
            valid=true;step=0;score=bytes;anchor=key;count=0;
            for(unsigned k=begin;k<end && count<picks.size();++k){
                Shape moved=temp[k];
                if(Shift(moved,vote.d))picks[count++]=moved;
            }
        }
    }
    bool Pending(unsigned frame)const noexcept{
        return count && step<steps && frame-first>=13 && frame-first<=480;
    }
    // Advance a maximum of one 64 KiB band on a quiet frame. Stay inside
    // the group that was predicted, even if a stale hint points at its edge.
    template<class Locate,class Add>
    void Advance(unsigned frame,Locate locate,Add add) {
        if(!Pending(frame))return;
        const auto i=step++;
        const int64_t delta=(i&1)?-int64_t((i/2+1)*band):int64_t(i/2*band);
        Shape start=anchor;
        if(!Shift(start,delta)||start.at>limit-start.bytes-band||
           start.at<picks[0].at || start.at+band>picks[count-1].at)return;
        ++attempts;
        const U match=locate(start,band);
        if(!match){++empty;return;}
        if(match<start.at || match>=start.at+band || (match-start.at)%16)return;
        const int64_t moved=int64_t(match)-int64_t(anchor.at);
        if(moved){
            ++found;
            for(unsigned k=0;k<count;++k){
                auto x=picks[k];
                if(Shift(x,moved) && add(x))++offers;
            }
        }
        Stop();
    }
};
