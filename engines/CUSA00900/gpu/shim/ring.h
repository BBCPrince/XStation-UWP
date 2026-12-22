// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "xs_gather.h"
#include <memory>
#include "borrow310.h"
extern "C" unsigned xs_read_borrow(const XsRead*,unsigned,XsBook*,uint64_t**);
#include "crowd.h"
namespace Vulkan {
struct RingBatch {
    bool enabled=false;
    unsigned long long reads=0,hits=0;
    bool Parallel() const {
        auto mode=Crowd::Mode();
        return mode=='O'||mode=='E'||mode=='A'||mode=='S'||mode=='G'||mode=='R'||mode=='I'||mode=='H'||mode=='B'||mode=='U'||mode=='L'||mode=='J'||mode=='W'||mode=='K'||mode=='Y'||mode=='Z'||mode=='F'||mode=='f'||mode=='Q'||mode=='V';
    }
    unsigned count=0;
    uint64_t first,end;
    XsRead list[16];
    std::unique_ptr<XsBook> storage;
    XsBook* usingBook=nullptr;
    uint64_t* offsets[16]{};
    void Group(uint64_t pos,bool want){
        if(want && !storage)storage.reset(new(std::nothrow) XsBook{});
        if(storage)xs_book_begin(storage.get(),pos,want);
        usingBook=want?storage.get():nullptr;
    }
    uint64_t Stamp(uint64_t end)const{
        return usingBook?xs_book_stamp(usingBook,end):end;
    }
    void Stats(unsigned next){
        if(!(next&7u) && storage){
            auto& bk=*storage;
            if(Crowd::Measuring() && bk.seen)
                std::printf("XsBorrow group=%u seen=%u same=%u bytes=%u saved=%u spill=%u\n",next/8-1,
                          bk.seen,bk.same,bk.copied,bk.equal_k,bk.spill);
            bk.seen=bk.same=bk.copied=bk.equal_k=bk.spill=0;
        }
    }
    template<class Ring> void Flush(Ring& ring){
        if(!count)return;
        reads+=count;
        if(usingBook)hits+=xs_read_borrow(list,count,usingBook,offsets);
        else if(Parallel()){
            const auto mode=Crowd::Mode();
            const auto g=Crowd::serial.load(std::memory_order_acquire)/8;
            if (mode=='O' || mode=='E' || (mode=='R' && ((g&3)==1||(g&3)==2))) hits+=xs_read_clipped(list,count);
            else if (mode!='W'||(g&3)==1||(g&3)==2) hits+=xs_read_span(list,count);
            else hits+=xs_read_parallel(list,count);
        }
        else xs_read_batch(list,count);
        ring.Flush(first,end-first);
        count=0;
    }
    template<class Ring> void Append(Ring& ring,uint64_t addr,uint64_t offset,uint64_t size,uint64_t* binding) {
        if(count && (count>=16 || offset<end || offset+size-first>32768))Flush(ring);
        if(!count)first=offset;
        end=offset+size;
        offsets[count]=binding;
        list[count++]={addr,ring.Data(offset),size};
    }
};
inline RingBatch& CommandRing() {
    static thread_local RingBatch value{};
    return value;
}
}
