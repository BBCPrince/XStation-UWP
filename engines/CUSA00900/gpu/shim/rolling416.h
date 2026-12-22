// SPDX-License-Identifier: GPL-2.0-or-later
// Included in Map405 after the read-only local model index.
// Only the renderer owner mutates this state. Each hint is expendable.
#include "zones418.h"
enum class Outcome416: unsigned { New, InCache, Scheduled, Used, Busy, Stale, Full, Unmapped, TooSlow, Count };
struct Rolling416 {
    using O=Outcome416;
    static constexpr unsigned Invalid=~0u, Reasons=unsigned(O::Count);
    struct State {
        unsigned next{},attempts{},last{};
        O status{};
        bool focused418=false;
    };
    struct Pick {
        XsForecast::Shape shape{};
        U word{};
        int priority=0;
        unsigned slot=Invalid;
        unsigned id=Invalid;
    };
    State state[std::size(entries)]{};
    U generation[std::size(models)]{};
    unsigned inView[std::size(models)]{};
    unsigned f=0,phase=0,stamp=0,lastMove=0;
    float x=0,y=0,z=0,vx=0,vz=0,dx=0,dz=0,speed=0;
    bool positioned=false,valid=false,moving=false;
    // Counts include retries. Miss categories classify on-demand requests only.
    U prefixCount=0,prefixBytes=0,suffixCount=0,suffixSaved=0,suffixBytes=0;
    Ahead418 ahead418;
    U focused=0,focusHit=0,frontHit=0;
    U probes419=0,pages419=0,expanded419=0,raised419=0,use419=0;
    bool noted420=false;
    U extra421=0,placed421=0,used421=0;
    unsigned Room421(int rank,U availableMiB,U liveMiB,U spareCount)const{
        if(!Load407::Elastic421() || rank<3100 || !ahead418.front.Any() ||
           ahead418.first>16.f || availableMiB<688u || liveMiB>664u || spareCount<9u)
            return 13;
        // At most 56 MiB more, reserved from idle 8 MiB uploads. Keep
        // at least 64 MiB ready for unpredicted, immediate draws.
        return 20;
    }
    unsigned arrivals=0,offers=0,skips[6]{},outcomes[Reasons]{},retry=0;
    U actual[Reasons]{},coverage[Reasons]{},notEligible=0,unmatched=0;
    U frameHits=0,frameBytes=0,allHits=0,maxCost=0,totalCost=0;
    unsigned frameCount=0,lastReport=0;
    uint16_t ids[512]{};
    static_assert(std::size(entries)<65535);
    unsigned batches424=0,small424=0,consumed424=0;
    U staged424=0,hits424=0;
    static constexpr unsigned Batch424=128u*1024;
    static bool Fits424(unsigned bytes,unsigned already){
        return !already || (already<Batch424 && bytes<65536 && bytes<=Batch424-already);
    }
    static bool Eligible(const Entry& e){
        return e.stamp && e.bytes>=(Load407::Small424()?16384u:65536u) && e.bytes<=3u*1024*1024 &&
            (e.width==0 || ((e.width==2||e.width==4) && !(e.bytes%e.width)));
    }
    void Track(unsigned now,unsigned sample,float cx,float cy,float cz,float fx,float fz){
        f=now;
        if(!sample || unsigned(now+2-sample)>56 || !(std::abs(cx)<50000 && std::abs(cy)<50000 && std::abs(cz)<50000)
           || !(fx*fx+fz*fz>0.01f && fx*fx+fz*fz<1.1f)){
            valid=false;positioned=false;speed=0;return;
        }
        if(positioned && sample==stamp){valid=moving && now-lastMove<64;return;}
        const unsigned elapsed=sample-stamp;
        float ax=cx-x,az=cz-z;
        float s=ax*ax+az*az;
        float n=1.f/std::sqrt(fx*fx+fz*fz);
        fx*=n;fz*=n;
        if(!positioned || !elapsed || elapsed>40 || s>64 || std::abs(cy-y)>6){
            speed=vx=vz=0;lastMove=now;valid=moving=false;
        }else{
            float a=std::min(1.f,.055f*elapsed);
            float scale=60.f/float(elapsed);
            vx+=a*(std::clamp(ax*scale,-10.f,10.f)-vx);
            vz+=a*(std::clamp(az*scale,-10.f,10.f)-vz);
            speed=std::min(8.f,std::sqrt(vx*vx+vz*vz));
            if(s>.015f){lastMove=now;moving=true;}
            valid=moving && now-lastMove<64;
        }
        x=cx;y=cy;z=cz;stamp=sample;positioned=true;
        // Camera yaw adds short-term steering. Motion remains useful while strafing.
        float u=fx*2.2f+vx,w=fz*2.2f+vz;
        const float norm=u*u+w*w;
        if(norm>.04f){float inv=1.f/std::sqrt(norm);dx=u*inv;dz=w*inv;}
        else{dx=fx;dz=fz;}
        ahead418.Track(x,y,z,dx,dz,valid?speed:0.f);
    }
    int Score(const Model& m)const{
        // Prefer the corridor the player is entering, allow side paths.
        float ahead=std::min(58.f,22.f+speed*7.1f);
        float best=0;
        for(unsigned k=m.start;k<m.start+m.count;k++){
            auto p=points[k];
            float u=p.x-x,w=p.z-z,dy=p.y-y;
            float along=u*dx+w*dz;
            if(along< -5 || along>ahead+38.f || std::abs(dy)>25.f)continue;
            float cross=w*dx-u*dz;
            float t=along-ahead;
            float dist=t*t*.58f+cross*cross*.86f+dy*dy*1.5f;
            if(dist>1660.f)continue;
            best=std::max(best,2130.f-dist-std::max(0.f,10.f-along)*40.f);
        }
        return ahead418.Score(m,x,y,z,dx,dz,speed,int(best));
    }
    // A movement score alone never exceeds 2130. A score over 3200
    // requires a placement visible ahead, outside the current group.
    static bool Accept422(int score,int rank){
        return score>3200 && rank>=3300;
    }
    Pick Choose(unsigned now){
        Pick q;
        if(!valid)return q;
        const bool focus422=Load407::Focus422();
        if(focus422 && !ahead418.front.Any())return q;
        // Bounded round-robin sweep. Never sort the whole file or scan a growing queue.
        constexpr unsigned slices=12;
        unsigned start=phase;phase=(phase+1)%slices;
        for(unsigned i=start;i<std::size(models);i+=slices){
            auto word=Reg411::model[i].load(std::memory_order_acquire);
            if(!word)continue;
            const unsigned age=now-Load407::When(word);
            if(!age || age>0x7fffffffu)continue;
            const auto& m=models[i];
            if(generation[i]!=word){
                generation[i]=word;++arrivals;
                for(unsigned j=m.first;j<m.end;j++)state[j]={};
            }
            const int s=Score(m);
            if(!s)continue;
            inView[i]=now;
            for(unsigned j=m.first;j<m.end;j++){
                auto& r=state[j];const auto& e=entries[j];
                if(!Eligible(e) || (r.next && int32_t(now-r.next)<0))continue;
                int rank=s+int(std::min(460u,e.bytes/3200u));
                if(focus422 && !Accept422(s,rank))continue;
                if(r.status==O::Stale || r.status==O::Unmapped)rank-=390;
                if(r.status==O::Used || r.status==O::InCache)rank-=100;
                // Existing large candidates win in their slice. Do not
                // let small entries lower a candidate's confidence score.
                if(q.priority && Load407::Small424() && ((e.bytes<65536)!=(q.shape.bytes<65536))){
                    if(e.bytes<65536)continue;
                }else if(rank<=q.priority)continue;
                const U at=Load407::Base(word)+e.offset;
                XsForecast::Shape v{at,e.stamp,e.bytes,e.width};
                if(at<Load407::low || at>Load407::low+Load407::span-e.bytes || !v.Valid())continue;
                q={v,word,rank,j,i};
            }
        }
        return q;
    }
    bool Current(const Pick& p)const{
        return p.slot<std::size(entries) && p.id<std::size(models) && p.word &&
            p.word==Reg411::model[p.id].load(std::memory_order_acquire);
    }
    void Result(const Pick& p,O kind){
        if(kind==O::Scheduled && p.priority>=3300)focused+=p.shape.bytes;
        if(p.slot>=std::size(entries))return;
        auto& r=state[p.slot];++offers;++outcomes[unsigned(kind)];
        if(r.status==O::Busy || r.status==O::Full || r.status==O::TooSlow)++retry;
        unsigned delay=0;
        switch(kind){
            case O::Scheduled:delay=254;r.attempts=0;break;
            case O::InCache:delay=54;r.attempts=0;break;
            case O::Stale:case O::Unmapped:delay=480;break;
            default:
                r.attempts=std::min(5u,r.attempts+1);
                delay=std::min(96u,6u<<r.attempts);break;
        }
        if(kind==O::Scheduled)r.focused418=p.priority>=3300;
        r.next=f+delay+(p.slot%7);r.status=kind;r.last=f;
    }
    void Observe(const Entry* e,U at,unsigned bytes,unsigned now){
        frameBytes+=bytes;
        if(!e){unmatched+=bytes;return;}
        const auto i=unsigned(e-entries);
        const auto word=Reg411::model[e->id].load(std::memory_order_acquire);
        if(!word || at!=Load407::Base(word)+e->offset){unmatched+=bytes;return;}
        if(!Eligible(*e)){notEligible+=bytes;return;}
        auto& r=state[i];
        const auto why=generation[e->id]==word ? r.status:O::New;
        actual[unsigned(why)]+=bytes;
        if(frameCount<std::size(ids))ids[frameCount++]=uint16_t(i);
        r={now+140,0,now,O::Used};
    }
    void Hit(unsigned j,unsigned bytes,unsigned now){
        if(j>=std::size(entries))return;
        if(ahead418.front.Any()){
            const auto& m=models[entries[j].id];
            for(unsigned k=m.start;k<m.start+m.count;k++){
                if(visible418[k].Intersects(ahead418.front)){frontHit+=bytes;break;}
            }
        }
        if(state[j].focused418)focusHit+=bytes;
        if(entries[j].bytes<65536){++consumed424;hits424+=bytes;}
        frameHits+=bytes;allHits+=bytes;
        state[j]={now+140,0,now,O::Used};
    }
    void Account(U us){totalCost+=us;maxCost=std::max(maxCost,us);}
    void Report(unsigned now,U volume,bool trace){
        for(unsigned j=0;j<Reasons;++j)coverage[j]+=actual[j];
        if(trace && (frameBytes+frameHits>=8*1024*1024 || frameHits>=4*1024*1024)){
            std::printf("XsHit416 f=%u demand=%llu hits=%llu other=%llu small=%llu new=%llu cache=%llu expired=%llu repeat=%llu busy=%llu stale=%llu full=%llu map=%llu late=%llu\n",now,
             frameBytes>>10,frameHits>>10,unmatched>>10,notEligible>>10,actual[0]>>10,actual[1]>>10,actual[2]>>10,actual[3]>>10,actual[4]>>10,actual[5]>>10,actual[6]>>10,actual[7]>>10,actual[8]>>10);
            // Only indices into the test's local map table, never game memory.
            char line[1100];
            for(unsigned i=0;i<frameCount;i+=128){
                int n=std::snprintf(line,sizeof line,"XsNeed416 f=%u",now);
                for(unsigned j=i;j<std::min(frameCount,i+128);++j)
                    n+=std::snprintf(line+n,sizeof(line)-n," %u",unsigned(ids[j]));
                std::puts(line);
            }
        }
        if(trace && (now-lastReport>=120 || volume>=8*1024*1024)){
            std::printf("XsRoll416 f=%u offers=%u cached=%u placed=%u busy=%u wrong=%u full=%u map=%u late=%u retries=%u hitKiB=%llu cost=%llu peak=%llu\n",now,offers,
             outcomes[1],outcomes[2],outcomes[4],outcomes[5],outcomes[6],outcomes[7],outcomes[8],retry,allHits>>10,totalCost,maxCost);
            std::printf("XsSkip416 f=%u motion=%u volume=%u spare=%u live=%u budget=%u empty=%u\n",now,skips[0],skips[1],skips[2],skips[3],skips[4],skips[5]);
            std::printf("XsExtent417 f=%u prefix=%llu prefixKiB=%llu end=%llu leadKiB=%llu tailB=%llu\n",
                 now,prefixCount,prefixBytes>>10,suffixCount,suffixSaved>>10,suffixBytes);
            std::printf("XsZone418 f=%u scans=%u approaching=%u selectedKiB=%llu usedKiB=%llu visibleKiB=%llu reach=%u\n",
               now,ahead418.scanned,ahead418.crossing,focused>>10,focusHit>>10,frontHit>>10,unsigned(ahead418.first*100.f));
            std::printf("XsPrep419 f=%u queries=%llu cold=%llu expanded=%llu grewKiB=%llu takenKiB=%llu\n",
                now,probes419,pages419,expanded419,raised419>>10,use419>>10);
            if(Load407::Elastic421())
                std::printf("XsRoom421 f=%u extra=%llu filledKiB=%llu usedKiB=%llu\n",
                    now,extra421,placed421>>10,used421>>10);
            if(Load407::Small424())std::printf("XsSmall424 f=%u staged=%u used=%u offeredKiB=%llu takenKiB=%llu batched=%u\n",
                now,small424,consumed424,staged424>>10,hits424>>10,batches424);
            lastReport=now;
        }
        frameBytes=frameHits=notEligible=unmatched=0;frameCount=0;
        for(auto& v:actual)v=0;
    }
};
