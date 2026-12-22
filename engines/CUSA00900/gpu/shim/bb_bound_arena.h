// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "video_core/buffer_cache/buffer.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"

namespace VideoCore {
// One entry can touch at most two 128 KiB stripes. Hash collisions only
// evict cached bounds. Updating a stripe never changes guest ownership.
struct IndexVersions {
    static constexpr u32 Shift=17, Slots=16384;
    inline static std::array<std::atomic<u64>,Slots> stamps{};
    static u64 Read(u64 address) {
        return stamps[(address>>Shift)&(Slots-1)].load(std::memory_order_acquire);
    }
    static void Changed(u64 address,u64 size) {
        if (!size) return;
        const u64 a=address>>Shift;
        const u64 count=std::min<u64>(Slots,((address+size-1)>>Shift)-a+1);
        for(u64 i=0;i<count;++i)
            stamps[(a+i)&(Slots-1)].fetch_add(1,std::memory_order_release);
    }
};

// The recording side alone resolves and uploads geometry. The generation is
// local to that thread and independent of timing counters and the recorder.
struct MeshUploads {
    inline static thread_local char input='-';
    inline static thread_local u32 index_width=0;
    inline static thread_local u64 packed_highest=~u64{0};
    static bool Packed() {
        static const bool packed=[]{
            const auto* p=std::getenv("BB_MESH_STORE");
            return p && p[0]=='1';
        }();
        return packed;
    }
    // The allocator asks for the end of the next vertex range only on a
    // cold miss. This synchronous hint controls empty capacity, never the
    // range uploaded, the data's owner, or the actual draw bounds.
    struct Adjacent {
        inline static thread_local const Adjacent* current=nullptr;
        const Adjacent* parent=current;
        const void* context;
        u64 (*end)(const void*);
        template<typename F> explicit Adjacent(const F& f)
            : context(&f),end([](const void* p)->u64{return (*static_cast<const F*>(p))();}) {
            current=this;
        }
        Adjacent(const Adjacent&)=delete;
        Adjacent& operator=(const Adjacent&)=delete;
        ~Adjacent() { current=parent; }
        static u64 End() { return current ? current->end(current->context) : 0; }
    };
    inline static thread_local const Buffer** held_index=nullptr;
    inline static thread_local u64 generation=0;
    static bool Enabled() {
        static const bool enabled=[] {
            const char* p=std::getenv("BB_EARLY_MESH_SUBMIT");
            return p && p[0]=='1';
        }();
        return enabled;
    }
    static bool Reuse() {
        static const bool reuse=[] {
            const char* p=std::getenv("BB_REUSE_WARM_MESH");
            return p && p[0]=='1';
        }();
        return reuse;
    }
    static bool CanKeep(bool resolved, bool moved, u64 start_tick, u64 tick,
                        u64 start_generation, u64 end_generation) {
        return resolved && !moved && start_tick==tick && start_generation==end_generation;
    }
    static bool Trace() {
        static const bool trace=[] {
            const char* p=std::getenv("BB_FLICKER_DETECT");
            return p && p[0]=='2';
        }();
        return trace;
    }
};

// A later resource can grow the arena selected for an earlier resource in
// the SAME command. Growth records its preservation copy immediately. Any
// later store via the old handle would never reach the replacement.
// Only the thread resolving resources mutates the dense arena table. No
// new allocations in the common case. No renderer or driver ABI changes.
class BindingMoves {
    struct Move { const Buffer* old; const Buffer* next; };
    inline static thread_local BindingMoves* active = nullptr;
    BindingMoves* parent;
    std::vector<Move> changes;
    // Only initialized slots are read. Identity is by host object, never
    // by a Vulkan handle which could be recycled after an upload flush.
    std::array<u32, Shader::NUM_BUFFERS> slots;
    std::array<u32, Vulkan::MaxVertexBufferCount> ranges;

    const Buffer* Current(const Buffer* b) const {
        for (const auto& move : changes) {
            if (move.old==b) b=move.next;
        }
        return b;
    }
    static u64 Relocate(const Buffer* old, const Buffer* next, u64 offset) {
        const auto address=old->CpuAddr()+offset;
        ASSERT(address>=next->CpuAddr() && address<next->CpuAddr()+next->SizeBytes());
        return next->Offset(address);
    }
    static void Note(const char* kind, u64 size) {
        static const bool enabled=[] {
            const char* p=std::getenv("BB_FLICKER_DETECT");
            return p && p[0]=='2';
        }();
        if (!enabled) return;
        static thread_local unsigned count=0;
        if (++count<=128 || (count&255)==0)
            std::printf("Binding refresh: kind=%s bytes=%llu count=%u record_us=%llu\n",
                kind,(unsigned long long)size,count,
                (unsigned long long)std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    template<class Read>
    static void Track(Read& read, const Buffer* next) {
        if (read.offset==0 && read.size==read.buffer->SizeBytes()) {
            read.size=next->SizeBytes(); // conservative unbounded read
        } else {
            read.offset=Relocate(read.buffer,next,read.offset);
        }
        read.buffer=next;
    }
public:
    BindingMoves() : parent(active) { active=this; }
    BindingMoves(const BindingMoves&)=delete;
    BindingMoves& operator=(const BindingMoves&)=delete;
    ~BindingMoves() { active=parent; }
    static void Moved(const Buffer* old, const Buffer* replacement) {
        if (MeshUploads::held_index && *MeshUploads::held_index==old)
            *MeshUploads::held_index=replacement;
        for (auto* scope=active;scope;scope=scope->parent)
            scope->changes.push_back({old,replacement});
    }
    static void StorageSlot(u32 ordinal, u32 slot) {
        if (active) active->slots[ordinal]=slot;
    }
    static void VertexSlot(u32 slot, u32 range) {
        if (active) active->ranges[slot]=range;
    }
    bool Empty() const { return changes.empty(); }

    bool Refresh(const Buffer*& b, u64& offset, u64 size) const {
        const auto* next=Current(b);
        if (next==b) return false;
        offset=Relocate(b,next,offset);
        ASSERT(size<=next->SizeBytes()-offset);
        b=next;
        return true;
    }
    template<class Buffers,class Infos>
    bool Storage(Buffers& bindings,Infos& infos) const {
        bool touched=false;
        for (u32 i=0;i<bindings.size();++i) {
            auto& b=bindings[i];
            const u64 old_offset=b.offset;
            if (!Refresh(b.buffer,b.offset,b.size)) continue;
            auto& info=infos[slots[i]];
            // The base change is page-aligned. Keep the same shader byte
            // adjustment, range and address of the descriptor-info object.
            const u64 adjust=old_offset-info.offset;
            ASSERT(adjust<=b.offset && info.range==b.size+adjust);
            info.offset=b.offset-adjust;
            info.buffer=b.buffer->Handle();
            Note(b.is_written?"storage-write":"storage-read",b.size);
            touched=true;
        }
        return touched;
    }

    template<class Reads,class Vertex,class MaybeIndex,class Index>
    bool Geometry(Reads& reads,Vertex& v,MaybeIndex& index,Index& ib) const {
        bool touched=false;
        for (u32 i=0;i<v.num_buffers;++i) {
            if (ranges[i]==~u32{0}) continue;
            const auto* old=reads[ranges[i]].buffer;
            const auto* next=Current(old);
            if (next==old) continue;
            v.host_offsets[i]=Relocate(old,next,v.host_offsets[i]);
            v.host_buffers[i]=next->Handle();
            Note("vertex",v.host_sizes[i]);
            touched=true;
        }
        for (auto& read:reads) {
            const auto* next=Current(read.buffer);
            if (next!=read.buffer) Track(read,next);
        }
        if (index) {
            const auto* old=index->buffer;
            const auto* next=Current(old);
            if (next!=old) {
                ib.offset=Relocate(old,next,ib.offset);
                ib.handle=next->Handle();
                Track(*index,next);
                Note("index",index->size);
                touched=true;
            }
        }
        return touched;
    }
};
} // namespace VideoCore
