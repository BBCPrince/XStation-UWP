/* SPDX-License-Identifier: GPL-2.0-or-later
 * The command producer alone uses this bounded verification cache. It
 * remembers CPU snapshots, never a pointer into guest or mapped GPU data.
 * The consumer may not retire offsets newer than floor while a group is
 * open. An unused destination remains part of normal ring bookkeeping.
 */
#pragma once
#include <stdint.h>
#include <string.h>
typedef struct XsEntry {
    uintptr_t at;
    uint32_t size, turn, dest, src;
} XsEntry;
typedef struct XsBook {
    uint64_t floor;
    uint32_t turn, cursor, packets, on;
    uint32_t seen, same, equal_k, spill, copied;
    XsEntry tags[512];
    unsigned char snapshots[131072];
} XsBook;
static inline void xs_book_begin(XsBook* p,uint64_t floor,int allowed){
    if(!allowed){p->on=0;return;}
    if(!p->on || p->packets>=32 || floor<p->floor || floor-p->floor>=524288){
        p->floor=floor;p->packets=p->cursor=0;
        if(!++p->turn){memset(p->tags,0,sizeof(p->tags));++p->turn;}
    }
    p->on=1;
    ++p->packets;
}
static inline uint64_t xs_book_stamp(const XsBook* book,uint64_t end){
    return book->on?book->floor:end;
}
/* Exactly the caller's already validated source and size. A changed byte
 * takes a fresh copy and ALWAYS gets the freshly allocated ring offset. */
static inline void xs_borrow(XsBook* book,uintptr_t a,const unsigned char *data,
                              unsigned size,void* dst,uint64_t* offset){
    if(!book || !offset || size<128 || size>8192 || !book->on){
        memcpy(dst,data,size);return;
    }
    ++book->seen;book->copied+=size;
    const unsigned idx=(unsigned)((a*UINT64_C(0x9e3779b185ebca87))>>55);
    XsEntry *entry=book->tags+idx;
    if(entry->turn==book->turn && entry->at==a && entry->size==size &&
       !memcmp(book->snapshots+entry->src,data,size)){
        *offset=entry->dest;
        ++book->same;book->equal_k+=size;return;
    }
    if(book->cursor+size>sizeof(book->snapshots) || *offset>UINT32_MAX){
        ++book->spill;memcpy(dst,data,size);return;
    }
    unsigned char* next=book->snapshots+book->cursor;
    memcpy(next,data,size);memcpy(dst,next,size);
    entry->at=a;entry->turn=book->turn;entry->size=size;
    entry->dest=(uint32_t)*offset;entry->src=book->cursor;
    book->cursor+=(size+15u)&~15u;
}
