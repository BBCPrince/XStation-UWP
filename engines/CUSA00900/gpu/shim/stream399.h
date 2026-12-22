// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>
#include <utility>
namespace XsUpload399 {
// The existing callback already guards through the submission following
// the final binding. Publish to the owner only after THAT fence is done.
// Captures retain a dropped slot until completion. They never refer to
// the cache, the scheduler or a previous logical mesh.
template<class Buffer>
class Retired {
    struct Slot {
        std::unique_ptr<Buffer> buffer;
        std::atomic<bool> ready{false};
        explicit Slot(std::unique_ptr<Buffer> b):buffer(std::move(b)){}
    };
    std::vector<std::shared_ptr<Slot>> waiting;
public:
    size_t size() const noexcept { return waiting.size(); }
    template<class Submit>
    void Retire(std::unique_ptr<Buffer> b, Submit submit) {
        auto slot=std::make_shared<Slot>(std::move(b));
        waiting.push_back(slot);
        submit([slot]() noexcept {slot->ready.store(true,std::memory_order_release);});
    }
    // Single consumer. Pending buffers count against the same reserve
    // as the idle ones. Never wait for a delayed callback.
    unsigned Drain(std::vector<std::unique_ptr<Buffer>>& spare, size_t limit) {
        unsigned n=0;
        for(size_t i=0;i<waiting.size();) {
            auto& slot=waiting[i];
            bool claim=slot->ready.load(std::memory_order_acquire);
            if(!claim && waiting.size()+spare.size()<=limit) { ++i;continue; }
            if(claim && spare.size()<limit) {spare.push_back(std::move(slot->buffer));++n;}
            if(i+1!=waiting.size())slot=std::move(waiting.back());
            waiting.pop_back();
        }
        return n;
    }
};
// Budget is the uncommitted amount reported by the app in MiB. Vary the
// reserve with memory pressure. Under pressure recycle nothing.
inline unsigned Target(uint64_t free_mib) noexcept {
    if(free_mib<480)return 0;
    if(free_mib<640)return 3;
    if(free_mib<752)return 7;
    return 14;
}
// Only an immutable index snapshot, exact format/stride and zero relative
// attribute offset can prove this bound. Preserve the cache admission floor
// for small buffers to avoid turning static inputs into per-frame streams.
inline uint32_t Bound(uint32_t bytes,uint32_t stride,uint64_t last,bool eligible) noexcept {
    constexpr uint32_t floor=16384+256;
    if(!eligible || stride==0 || bytes<=floor || last>=bytes/stride)return bytes;
    const uint64_t end=(last+1)*stride+16;
    if(end>=bytes)return bytes;
    return end<floor ? floor:uint32_t(end);
}
}
