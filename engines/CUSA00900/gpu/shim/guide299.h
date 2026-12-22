// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <vector>
namespace XsForecast {
using U=uint64_t;
constexpr unsigned MiB=1u<<20;
struct Shape {
    U at,stamp;
    unsigned bytes,width;
    U Key()const{return U(bytes)*8+width;}
    bool Valid()const{
        return bytes>=16384 && bytes<=4*MiB && at>=65536 && at<(U(1)<<46) &&
            (!width || ((width==2||width==4) && bytes%width==0));
    }
};
struct Past{Shape x;unsigned frame;};
struct Vote{
    int64_t d=0;
    unsigned when=0,count=0;
    U seen[4]{},sent[8]{};
    U lo=~U(0),hi=0;
    bool add(unsigned i,U at,unsigned f){
        U& part=seen[i/64];const U flag=U(1)<<(i&63);
        if(part&flag)return false;
        if(count==0)when=f;
        part|=flag;++count;
        lo=std::min(lo,at);hi=std::max(hi,at);
        return count==3 || count==10;
    }
};
struct Pattern{
    std::vector<Shape> cues,targets;
    std::array<Vote,32> shifts{};
    std::array<Vote,16> distant{};
    unsigned learned=0;
};
#include "relocate395.h"
struct Hint{Shape mesh;unsigned start,tries=0;bool relocated=false;};
#include "window305.h"
struct Plan{
    static constexpr unsigned HistoryLimit=8192, MaxHints=3072;
    std::deque<Past> history;
    std::deque<Pattern> patterns;
    std::vector<Shape> batch;
    std::deque<Hint> todo;
    Window window;
    unsigned distantGroups=0;
    Relocate reloc;
    unsigned lines=0,enqueued=0,same=0,hot=0,due=0,changed=0,missing=0,tried=0,blocked=0;
    U placed=0,requested=0,used=0,work=0,peak=0,anchors=0;
    void Add(U at,unsigned bytes,unsigned width,U stamp){
        Shape x{at,stamp,bytes,width};
        if(x.Valid()&&batch.size()<2048)batch.push_back(x);
    }
    void Learn(unsigned frame,bool trace){
        Pattern p{};
        unsigned first=frame>440?frame-440:0;
        for(auto it=history.rbegin();it!=history.rend() && it->frame>=first && p.cues.size()<512;++it){
            if(it->frame+36>frame)continue;
            p.cues.push_back(it->x);
        }
        if(p.cues.size()<6)return;
        auto byKey=[](const Shape& a,const Shape& b){return a.Key()<b.Key();};
        std::sort(p.cues.begin(),p.cues.end(),byKey);
        unsigned count=0;
        for(unsigned i=0;i<p.cues.size();){
            auto j=i+1;
            while(j<p.cues.size() && p.cues[j].Key()==p.cues[i].Key())++j;
            if(j-i==1)p.cues[count++]=p.cues[i];
            i=j;
        }
        p.cues.resize(count);
        if(count<6)return;
        if(count>256)p.cues.erase(p.cues.begin(),p.cues.end()-256);
        for(auto x:batch)if(x.stamp && x.bytes>=32768)p.targets.push_back(x);
        if(p.targets.size()<6)return;
        std::sort(p.targets.begin(),p.targets.end(),[](auto& x,auto& y){return x.bytes>y.bytes;});
        if(p.targets.size()>512)p.targets.resize(512);
        U size=0;for(auto& t:p.targets)size+=t.bytes;
        if(size<16*MiB)return;
        p.learned=frame;
        if(trace)std::printf("XsLearn frame=%u anchors=%u targets=%u mib=%u\n",frame,
            unsigned(p.cues.size()),unsigned(p.targets.size()),unsigned(size/MiB));
        patterns.emplace_front(std::move(p));
        if(patterns.size()>6)patterns.pop_back();
    }
    void Offer(const Pattern& p,Vote& v,unsigned frame){
        ++anchors;
        if(v.count==10)reloc.Consider(p,v,frame);
        for(unsigned slot=0;slot<p.targets.size();slot++){
            auto x=p.targets[slot];
            U& word=v.sent[slot/64];const U mask=U(1)<<(slot&63);
            if(word&mask)continue;
            if(x.at+48*MiB<v.lo || x.at>v.hi+48*MiB)continue;
            if(v.d<0 && U(-v.d)>x.at)continue;
            x.at=U(int64_t(x.at)+v.d);
            if(!x.Valid())continue;
            if(v.d<-int64_t(1024)*MiB || v.d>int64_t(1024)*MiB){
                const U first=U(1)<<36,end=first+8192ull*MiB;
                if(x.at<first || x.at>end-x.bytes)continue;
            }
            if(todo.size()>=MaxHints)return;
            word|=mask;
            if(window.Post(x,frame)){todo.push_back({x,frame});++enqueued;}
        }
    }
    void Match(Pattern& p,const Shape& x,unsigned frame){
        auto it=std::lower_bound(p.cues.begin(),p.cues.end(),x.Key(),
            [](const Shape& a,U key){return a.Key()<key;});
        if(it==p.cues.end() || it->Key()!=x.Key())return;
        const auto d=int64_t(x.at)-int64_t(it->at);
        if(d%16)return;
        const bool distantMove=d<-int64_t(1024)*MiB || d>int64_t(1024)*MiB;
        if(distantMove){
            constexpr U first=U(1)<<36,last=first+8192ull*MiB;
            auto inside=[=](const Shape& q){return q.Valid() && q.at>=first && q.at<=last-q.bytes;};
            if(!inside(x)||!inside(*it))return;
        }
        Vote* best=nullptr;
        auto pick=[&](auto& bins){
            for(auto& q:bins){
                if(q.count && frame-q.when>590)q={};
                if(q.count && q.d==d){best=&q;break;}
                if(!best || q.count<best->count)best=&q;
            }
        };
        if(distantMove)pick(p.distant);else pick(p.shifts);
        if(!best->count||best->d!=d){
            if(best->count>=3)return;
            *best={};best->d=d;
        }
        if(best->add(unsigned(it-p.cues.begin()),it->at,frame) && (!distantMove || best->count==10)){
            if(distantMove)++distantGroups;
            Offer(p,*best,frame);
        }
    }
    unsigned Finish(unsigned f,bool trace){
        while(!todo.empty()&&f-todo.front().start>550)todo.pop_front();
        window.Feed(f,todo);
        if(batch.empty())return 0;
        U volume=0;
        for(auto& x:batch)volume+=x.bytes;
        if(volume>=28*MiB && volume<=128*MiB){
            if(trace)window.Report(f,batch);
            Learn(f,trace);
        }
        // Large synchronous loads are the destination. Only small groups
        // from preceding frames serve as predictors.
        if(volume<28*MiB){
            for(auto& p:patterns)if(f-p.learned>600)
                for(auto& x:batch)Match(p,x,f);
        }
        for(auto& x:batch)history.push_back({x,f});
        batch.clear();
        while(history.size()>HistoryLimit)history.pop_front();
        return unsigned(std::min<U>(volume,~0u));
    }
    void Stats(unsigned f,bool trace) {
        if(trace && (f%128u)==0 && (tried||anchors||blocked||used)){
            std::printf("XsAhead f=%u votes=%llu queued=%u left=%u tried=%u changed=%u missing=%u skip=%u present=%u low=%u put=%llu use=%llu cost=%llu peak=%llu\n",
                f,(unsigned long long)anchors,enqueued,unsigned(todo.size()),tried,changed,missing,same,hot,blocked,
                (unsigned long long)(placed>>10),(unsigned long long)(used>>10),
                (unsigned long long)work,(unsigned long long)peak);
        }
    }
};
}
