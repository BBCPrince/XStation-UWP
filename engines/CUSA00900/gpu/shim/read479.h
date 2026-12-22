// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "merge479.h"
#include "trace478.h"
namespace Read479 {
inline thread_local History history;
enum Flag : D { Write=1, Inline=2, Eligible=4, Hit=8, Dirty=16, Direct=32,
                Staged=64, Predicted=128, Failed=256, TooLarge=512, Verified=1024 };
struct Sample {
    U start{Route478::us()},wait{},copy{},release{},bytes{},slices{},joined{},lookup{};
    D flags{};
    void write(bool ok){ if(!ok) flags|=Failed; }
    // Entries share one time span and thread id. The log writer runs
    // elsewhere. Record guest offsets and sizes only, never payload data.
    void emit(U submitted,U frame,U addr,U size,Range w,U reused) const {
        if(!Route478::enabled.load(std::memory_order_relaxed))return;
        const U end=Route478::us();
        const auto part=[&](D k,U v){Route478::log(static_cast<Route478::Kind>(k),start,end,D(v));};
        const bool wide=(addr>>48)||(w.a>>48)||(size>>32)||(w.size()>>32)||(bytes>>32)||
            slices>65535||joined>65535;
        part(100,flags|(wide?D(TooLarge):0u));
        part(101,frame);part(102,addr);part(103,size);part(104,w.a);part(105,w.size());
        part(106,(addr>>32)|((w.a>>32)<<16));part(107,reused);
        part(108,bytes);part(109,(joined<<16)|slices);
        part(110,start-submitted);part(111,lookup);part(112,wait);part(113,copy);part(114,release);
    }
};
inline thread_local Sample* active{};
struct Link {
    Sample *old;
    explicit Link(Sample* next):old(active){active=next;}
    ~Link(){active=old;}
};
}
