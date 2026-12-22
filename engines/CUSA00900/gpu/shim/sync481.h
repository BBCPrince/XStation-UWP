// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "ready481.h"
#include <functional>
namespace Ready481 {
// Only the owning scheduler can run this callback. It is bound and cleared
// with the mapped buffer cache, after its workers stop before destruction.
// The recorder thread only signals progress and never touches that cache.
struct Completion {
    std::atomic<const void*> owner{};
    std::function<void()> check;
    std::atomic<U> inside{};
    void attach(const void* p,std::function<void()> fn){
        check=std::move(fn);
        owner.store(p,std::memory_order_release);
    }
    void detach(){
        owner.store(nullptr,std::memory_order_release);
        check={};
    }
    bool due(const void* p) const{
        return mail.pending.load(std::memory_order_acquire) &&
               owner.load(std::memory_order_acquire)==p;
    }
    void visit(const void* p){
        if(!due(p))return;
        auto before=mail.hit.load(std::memory_order_relaxed);
        check();
        if(mail.hit.load(std::memory_order_relaxed)!=before)++inside;
    }
};
inline Completion completion;
inline thread_local const void* flushing{};
struct FlushScope {
    const void* last;
    explicit FlushScope(const void* p):last(std::exchange(flushing,p)){}
    ~FlushScope(){flushing=last;}
};
}
