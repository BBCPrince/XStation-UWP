// SPDX-License-Identifier: GPL-2.0-or-later
// Local collision bounds are coarse hints only. They never affect visibility
// decisions in the game or grant permission to access guest memory.
struct Bits418 {
    U a{},b{},c{},d{};
    void Add(const Bits418& x) {
        a|=x.a;b|=x.b;c|=x.c;d|=x.d;
    }
    bool Intersects(const Bits418& x)const{
        return ((a&x.a)|(b&x.b)|(c&x.c)|(d&x.d))!=0;
    }
    bool Any()const{return (a|b|c|d)!=0;}
};
struct Zone418 {
    float x0,y0,z0,x1,y1,z1;
    Bits418 mask;
    static bool Clip(float origin,float dir,float lo,float hi,float& a,float& b){
        if(std::abs(dir)<.0001f)return origin>=lo && origin<=hi;
        float start=(lo-origin)/dir,stop=(hi-origin)/dir;
        a=std::max(a,std::min(start,stop));
        b=std::min(b,std::max(start,stop));
        return a<=b;
    }
    bool Ray(float x,float y,float z,float dx,float dz,float range,float& dist)const{
        if(y<y0-2.f || y>y1+6.f)return false;
        float a=0,b=range;
        if(!Clip(x,dx,x0,x1,a,b)||!Clip(z,dz,z0,z1,a,b))return false;
        dist=a;return b>=a;
    }
};
#include "hints418.h"
struct Ahead418 {
    Bits418 here{},front{},next{};
    float first=0;
    unsigned scanned=0,crossing=0;
    void Track(float x,float y,float z,float dx,float dz,float speed){
        here={};front={};next={};first=0;
        if(speed<.55f)return;
        const float range=std::clamp(7.f+speed*4.5f,11.f,29.f);
        float at[std::size(zones418)]{};
        float closest=range+1.f;
        ++scanned;
        for(unsigned i=0;i<std::size(zones418);++i){
            const auto& q=zones418[i];
            float t=0;
            if(!q.Ray(x,y,z,dx,dz,range,t))continue;
            if(t<.4f)here.Add(q.mask);
            else {
                at[i]=t;closest=std::min(closest,t);
            }
        }
        if(closest>range)return;
        first=closest;
        for(unsigned i=0;i<std::size(zones418);++i){
            if(!at[i])continue;
            if(at[i]<=closest+2.f)front.Add(zones418[i].mask);
            else next.Add(zones418[i].mask);
        }
        ++crossing;
    }
    int Score(const Model& m,float x,float y,float z,float dx,float dz,float speed,int regular)const{
        // A current room and a future room may see the same placement.
        // Favor the newly visible set, but never reject a draw or its normal cache path.
        int best=0;
        const float ahead=std::min(60.f,18.f+speed*7.6f);
        if(front.Any())for(unsigned k=m.start;k<m.start+m.count;++k){
            const auto& bits=visible418[k];
            const bool firstTier=bits.Intersects(front);
            if(!firstTier&&!bits.Intersects(next))continue;
            const auto& p=points[k];
            float u=p.x-x,w=p.z-z,h=p.y-y,travel=u*dx+w*dz,side=w*dx-u*dz;
            if(travel< -16.f || travel>135.f || std::abs(side)>82.f || std::abs(h)>40.f)continue;
            float lost=(travel-ahead)*(travel-ahead)*.19f+side*side*.38f+h*h*.55f;
            // Prioritize the first boundary, with fallbacks for overlapping boxes
            // and assets with more than one placement.
            int bonus=(firstTier ? 5400:3600)-(bits.Intersects(here) ? 2200:0);
            best=std::max(best,bonus-int(std::min(2100.f,lost)));
        }
        return std::max(best,regular);
    }
};
