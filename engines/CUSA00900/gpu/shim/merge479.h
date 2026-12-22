// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
namespace Read479 {
using U=std::uint64_t;
using D=std::uint32_t;
constexpr U page=4096, cap=512*1024;
struct Range {
    U a{}, z{};
    bool valid() const { return a<z && z-a<=cap && ((a|z)&(page-1))==0; }
    U size() const { return z-a; }
};
struct Key {
    const void* owner{};
    U handle{},base{},bytes{},frame{};
    bool operator==(const Key&)const=default;
};
struct Decision {
    Range rest{};
    bool touched{},dirty{};
};
// The history contains hints only, never bytes or mappings. A hit alone
// cannot authorize a read. All hits must pass the current ownership checks
// on the serialized command processor, AFTER draining outstanding draws.
struct History {
    std::array<Range,64> regions{};
    Key key{};
    unsigned count{},next{};
    U last{};
    void begin(Key k,U now) {
        if(!(k==key) || now<last || now-last>50000) {count=next=0;key=k;}
        last=now;
    }
    void remember(Range r){
        if(!r.valid()) return;
        regions[next]=r;
        next=(next+1)%regions.size();
        if(count<regions.size())++count;
    }
    template<class Clean> Decision reduce(Range in,Clean clean) const {
        Decision d{in};
        if(!in.valid())return d;
        // Trim only covered edges. Never widen, punch holes, or split a
        // single synchronization into multiple GPU submissions.
        for(unsigned i=0;i<count && d.rest.a<d.rest.z;++i){
            auto& r=d.rest;
            auto prev=regions[(next+regions.size()-1-i)%regions.size()];
            const Range part{std::max(r.a,prev.a),std::min(r.z,prev.z)};
            if(part.a>=part.z)continue;
            d.touched=true;
            if(part.a!=r.a && part.z!=r.z) continue;
            if(!clean(part)){d.dirty=true;return {in,true,true};}
            if(part.a==r.a)r.a=part.z;else r.z=part.a;
        }
        return d;
    }
};
// Only join exact neighbors inside the same selected window. No new
// source bytes, no gaps (even a single byte might belong to the CPU).
inline bool joinable(U previous,U bytes,U offset,U length,U size){
    return bytes && length && previous<size && bytes<=size-previous &&
           previous+bytes==offset && length<=size-offset && bytes<=cap && length<=cap-bytes;
}
template<class C> bool append(C& copies,U& padded,U offset,U bytes,U capacity,bool merge) {
    if(!merge || copies.empty())return false;
    auto& prev=copies.back();
    if(!joinable(prev.srcOffset,prev.size,offset,bytes,capacity))return false;
    prev.size+=bytes;
    padded=prev.dstOffset+((prev.size+63u)&~U(63));
    return true;
}
}
