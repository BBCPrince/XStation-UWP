// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// XStation 0.1.4.425: readback of memory the copy shader wrote, without waiting for the GPU.
//
// Bloodborne patches its constant pool with a compute "copy shader": about 57 dispatches per
// frame of about 1000 tiny ranges each, copied GPU-side from a staging area.  The HLE of that
// shader marks the bounding range of every batch GPU-modified.  When the game then writes any
// byte of such a page, the buffer cache first has to bring the GPU's bytes into guest memory,
// and when the copy was recorded during the last frame the GPU has not run it yet: the render
// thread waited 12-31 ms for it (a dropped frame, about fifteen times per 100 s of play).
//
// The bytes the GPU is going to write are known on the CPU: they are the source ranges in
// guest memory at the time of the dispatch.  This file keeps them (control list and source
// bytes of every dispatch, read on a copy thread before the guest may reuse them) for the last
// few frames.  A readback whose unfinished writers are all such dispatches takes the finished
// bytes from the mapped arena and replays the unfinished copies on top, instead of waiting.
//
// Why that is the same result.  Per 4 KiB page the arena is written, in recording order, by
// uploads of the whole page from guest memory, by copy-shader dispatches, and by "hard" writers
// (shaders, DMA, arena moves) that are not reproduced here.  A page that holds GPU-written bytes
// is write-protected and clean from its first GPU write until its readback, so guest memory
// still equals the page's last upload plus what earlier readbacks stored.
//  - hard writer unfinished: not handled, the caller waits as before.
//  - last upload finished: the arena holds everything finished; the unfinished dispatches are
//    replayed in order (replaying one the GPU is running or has just run stores the same bytes).
//  - last upload unfinished: guest memory is that upload; every dispatch recorded since it is
//    replayed in order.
//
// xs-read425.txt in the game-user folder: absent or '0' = off, '1' = predict and compare with
// what the GPU delivers (the wait still happens: a proof run), '2' = use the prediction when the
// old path would wait.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
#include "bbport_copy.h"
#include "core/memory.h"

namespace Read425 {
using U = std::uint64_t;
using B = unsigned char;

inline int Setting() {
    static const int value = [] {
        const char* root = std::getenv("BB_GPU_USER_DIR");
        if (!root) return 0;
        auto* f = std::fopen((std::string(root) + "\\xs-read425.txt").c_str(), "rb");
        if (!f) return 0;
        const int c = std::fgetc(f);
        std::fclose(f);
        const int mode = c == '1' ? 1 : c == '2' ? 2 : 0;
        std::printf("XsRead425 mode=%d\n", mode);
        return mode;
    }();
    return value;
}
inline bool Active() { return Setting() > 0; }

// Per 4 KiB page: the submission tick of the last event of one kind, and for uploads its place
// in the order of dispatches.  A slot holds one page; a page that lost its slot to another one
// (2 GiB apart) reads as unknown and the caller takes the old waiting path.
struct Stamps {
    static constexpr U Slots = 1u << 19;
    struct Slot {
        std::uint32_t page, tick;
        U seq;
    };
    struct Value {
        bool known;
        U tick, seq;
    };
    Slot* slots = nullptr;
    void Stamp(U address, U bytes, U tick, U seq = 0) noexcept {
        if (!bytes || !tick) return;
        if (!slots) slots = static_cast<Slot*>(std::calloc(Slots, sizeof(Slot)));
        if (!slots) return;
        const U first = address >> 12, last = (address + bytes - 1) >> 12;
        for (U p = first; p <= last; ++p) {
            auto& s = slots[p & (Slots - 1)];
            if (s.page == std::uint32_t(p) && s.tick > tick) continue;
            s = {std::uint32_t(p), std::uint32_t(tick), seq};
        }
    }
    Value Get(U page) const noexcept {
        if (!slots) return {true, 0, 0};
        const auto& s = slots[page & (Slots - 1)];
        if (!s.tick) return {true, 0, 0};
        if (s.page != std::uint32_t(page)) return {false, 0, 0};
        return {true, s.tick, s.seq};
    }
};
// uploads: guest memory copied into an arena.  hard: any other change of arena content that
// this file cannot reproduce (shader and DMA writes, a new arena filled from the old one).
inline Stamps uploads, hard;
inline thread_local char origin = 0;   // who asks for a written buffer: F = DMA fill, C = DMA copy
inline thread_local U shader = 0;      // hash of the shader that binds a written buffer
inline thread_local bool mirror = false; // the written buffer asked for now is reproducible

// A new arena is filled from the ones it replaces by GPU copies.
struct Moves {
    struct Move {
        U base, size, tick;
    };
    Move list[64]{};
    U next = 0, lost = 0;
    void Add(U base, U size, U tick) {
        auto& m = list[next++ % 64];
        if (m.tick > lost) lost = m.tick;
        m = {base, size, tick};
    }
    template <class Ready>
    bool Pending(U lo, U hi, Ready&& ready) {
        if (lost && !ready(lost)) return true;
        for (auto& m : list) {
            if (!m.tick) continue;
            if (ready(m.tick)) m.tick = 0;
            else if (m.base < hi && lo < m.base + m.size) return true;
        }
        return false;
    }
};
inline Moves moves;

// Census of the writers that are not reproduced (diagnostics).
struct Census {
    struct Entry {
        U key, bytes, count;
    };
    Entry list[96]{};
    U total = 0;
    static U Key(char kind, U hash, U bytes) { return U(B(kind)) | (hash & 0xffffffffu) << 8 | std::min<U>(bytes >> 2, 0xffffffu) << 40; }
    void Note(char kind, U hash, U bytes) {
        const U key = Key(kind, hash, bytes);
        for (auto& e : list) {
            if (e.count && e.key != key) continue;
            e.key = key;
            e.bytes = bytes;
            ++e.count;
            break;
        }
        if (!(++total & 16383)) Print();
    }
    void Print() const {
        std::printf("XsHard425 total=%llu", (unsigned long long)total);
        for (const auto& e : list)
            if (e.count)
                std::printf(" %c:%08llx:%llu*%llu", char(e.key & 255), (unsigned long long)(e.key >> 8 & 0xffffffffu),
                            (unsigned long long)e.bytes, (unsigned long long)e.count);
        std::printf("\n");
    }
};
inline Census census;

inline void Hard(U address, U bytes, U tick, bool texel) {
    const char kind = origin ? origin : texel ? 'T' : 'S';
    const U hash = origin ? 0 : shader;
    hard.Stamp(address, bytes, tick, Census::Key(kind, hash, bytes));
    census.Note(kind, hash, bytes);
}
inline void DmaNote(char kind, U dst, U src, U bytes, bool dst_gds, bool src_gds, bool dst_gpu, bool src_gpu, bool image) {
    static U count = 0;
    if (++count <= 200 || !(count & 1023))
        std::printf("XsDma425 n=%llu kind=%c dst=%llx src=%llx bytes=%llu gds=%d%d gpu=%d%d image=%d\n",
                    (unsigned long long)count, kind, (unsigned long long)dst, (unsigned long long)src,
                    (unsigned long long)bytes, int(dst_gds), int(src_gds), int(dst_gpu), int(src_gpu), int(image));
}

struct Job {
    struct Row {
        std::uint32_t dst, src, end;
    };
    U src = 0, dst = 0, stride = 0, n = 0;
    U seq = 0;
    U tick = 0;            // submission that holds the dispatch; 0 while it is being recorded
    bool poisoned = false; // a source range was GPU-modified: guest memory may not hold it
    std::vector<Row> table; // copied when the dispatch is recorded
    // Filled on a copy thread:
    std::atomic<bool> filled{false};
    bool usable = false;
    U lo = 0, hi = ~U(0);            // destination bounds
    std::vector<std::uint32_t> at;   // per row: offset of its bytes in `data`
    std::vector<B> data;
    static constexpr U Gap = 256;         // source rows closer than this are read together
    static constexpr U MaxData = 512u << 10;
    static constexpr U MaxReads = 96;

    U Dst(const Row& r) const { return std::uint32_t(r.dst * std::uint32_t(stride)); }
    U Src(const Row& r) const { return std::uint32_t(r.src * std::uint32_t(stride)); }
    U Size(const Row& r) const { return std::uint32_t((r.end + 1) * std::uint32_t(stride)); }

    void Fill() {
        // Rows sorted by source offset, merged into few reads of guest memory.
        static thread_local std::vector<std::uint32_t> order;
        order.resize(n);
        bool sorted = true;
        for (U i = 0; i < n; ++i) {
            order[i] = std::uint32_t(i);
            if (i && Src(table[i]) < Src(table[i - 1])) sorted = false;
        }
        if (!sorted)
            std::sort(order.begin(), order.end(),
                      [&](std::uint32_t a, std::uint32_t b) { return Src(table[a]) < Src(table[b]); });
        struct Read {
            U from, to, offset;
        };
        static thread_local std::vector<Read> reads;
        reads.clear();
        at.resize(n);
        U total = 0, dmin = ~U(0), dmax = 0;
        bool fits = true;
        for (U i = 0; i < n; ++i) {
            const Row& r = table[order[i]];
            const U s = Src(r), size = Size(r);
            dmin = std::min(dmin, Dst(r));
            dmax = std::max(dmax, Dst(r) + size);
            if (reads.empty() || s > reads.back().to + Gap) {
                reads.push_back({s, s, total});
            }
            auto& last = reads.back();
            if (s + size > last.to) {
                total += s + size - last.to;
                last.to = s + size;
            }
            at[order[i]] = std::uint32_t(last.offset + (s - last.from));
            if (total > MaxData || reads.size() > MaxReads) {
                fits = false;
                break;
            }
        }
        lo = dst + (n ? dmin : 0);
        hi = dst + (n ? dmax : 0);
        if (fits) {
            data.resize(total);
            auto* memory = Core::Memory::Instance();
            for (const auto& r : reads)
                if (r.to > r.from) memory->CopySparseMemory(src + r.from, data.data() + r.offset, r.to - r.from);
        } else {
            lo = 0;
            hi = ~U(0);
        }
        usable = fits;
        filled.store(true, std::memory_order_release);
    }
};

struct Log {
    static constexpr U Size = 256; // dispatches kept: about four frames
    std::mutex lock;
    Job jobs[Size];
    U head = 0;  // sequence number of the newest dispatch; job k is jobs[k % Size]
    U lost = 0;  // latest tick of a dispatch whose slot was reused
    U dispatches = 0, rows = 0, bytes = 0, reads = 0, poisoned = 0, unusable = 0;
    Job& At(U seq) { return jobs[seq % Size]; }
};
inline Log log;
inline thread_local Job* current = nullptr; // the calling thread's dispatch being recorded

/// `rows` is the dispatch's control list in guest memory, read by the caller right after.
inline Job* Begin(const void* rows, U n, U src, U dst, U stride) {
    if (!Active()) return nullptr;
    Job* job;
    {
        std::scoped_lock lk{log.lock};
        job = &log.At(log.head + 1);
        if (job->seq) {
            if (!job->tick) log.lost = ~U(0) >> 1; // never closed: unknown
            else if (job->tick > log.lost) log.lost = job->tick;
            log.rows += job->n;
            log.bytes += job->data.size();
            if (job->poisoned) ++log.poisoned;
            if (!job->usable) ++log.unusable;
            if (!(++log.dispatches & 4095))
                std::printf("XsCopy425 dispatches=%llu rows=%llu srcKiB=%llu poisoned=%llu big=%llu\n",
                            (unsigned long long)log.dispatches, (unsigned long long)log.rows,
                            (unsigned long long)(log.bytes >> 10), (unsigned long long)log.poisoned,
                            (unsigned long long)log.unusable);
        }
        ++log.head;
        job->src = src;
        job->dst = dst;
        job->stride = stride;
        job->n = n;
        job->seq = log.head;
        job->tick = 0;
        job->poisoned = false;
        job->filled.store(false, std::memory_order_relaxed);
        job->usable = false;
        job->lo = 0;
        job->hi = ~U(0);
        job->table.resize(n);
        if (n) std::memcpy(job->table.data(), rows, n * sizeof(Job::Row));
    }
    current = job;
    // The sources stay valid until the guest sees the end of this command buffer; submissions
    // and guest-visible fences wait for the copy threads.
    BbCopy::Async([job] { job->Fill(); });
    return job;
}
inline void Source(Job* job, bool gpu_modified) {
    mirror = !gpu_modified;
    if (gpu_modified) job->poisoned = true;
}
inline void End(Job* job, U tick) {
    mirror = false;
    if (!job) return;
    std::scoped_lock lk{log.lock};
    job->tick = tick ? tick : 1;
    current = nullptr;
}
/// Place of an upload in the order of dispatches: copies of dispatches with at least this
/// sequence number land in the arena after it.
inline U UploadOrder() { return current ? current->seq : log.head + 1; }

struct Range {
    U address, size, offset;
};
struct Result {
    bool valid = false;
    bool fresh = false; // an upload of these pages is in the submission being recorded
    const char* why = "off";
    U blocker = 0, blocked = 0; // packed kind, shader and size of the first unfinished hard writer
    U at = 0;
    std::vector<B> bytes;
    std::vector<Range> ranges;
    U pending = 0, applied = 0, guest_pages = 0, pages = 0, total = 0;
};
struct Counters {
    U calls = 0, valid = 0, used = 0, compared = 0, bad_calls = 0, bad_bytes = 0;
};
inline Counters counters;

/// Every source read started so far is finished: nothing may store into guest memory before.
inline void Settle() { BbCopy::WaitAsync(); }

/// Fills `out.bytes` with what guest memory must hold in `out.ranges` (ascending, inside one
/// arena) once the GPU has run everything recorded so far.  `ready(tick)` tells whether the GPU
/// has finished a submission (it only moves forward); `current` is the one being recorded.
template <class Ready>
inline void Predict(Result& out, const B* arena_data, U arena_base, U arena_size, U current_tick,
                    Ready&& ready) {
    out.valid = out.fresh = false;
    out.blocker = out.blocked = out.at = 0;
    out.pending = out.applied = out.guest_pages = out.pages = out.total = 0;
    ++counters.calls;
    if (out.ranges.empty()) {
        out.why = "empty";
        return;
    }
    const U lo = out.ranges.front().address;
    const U hi = out.ranges.back().address + out.ranges.back().size;
    const U page0 = lo >> 12, pages = ((hi - 1) >> 12) - page0 + 1;
    if (lo < arena_base || hi > arena_base + arena_size || pages > 4096) {
        out.why = "bounds";
        return;
    }
    if (moves.Pending(lo, hi, ready)) {
        out.why = "arena";
        return;
    }
    std::scoped_lock lk{log.lock};
    struct Page {
        bool wanted = false, guest = false;
        U seq = 0;
    };
    static thread_local std::vector<Page> info;
    info.assign(pages, {});
    for (const auto& r : out.ranges) {
        out.total = std::max(out.total, r.offset + r.size);
        for (U p = r.address >> 12; p <= (r.address + r.size - 1) >> 12; ++p)
            info[p - page0].wanted = true;
    }
    // 1. Nothing this file cannot reproduce may be unfinished on these pages.
    for (U i = 0; i < pages; ++i) {
        if (!info[i].wanted) continue;
        ++out.pages;
        const auto h = hard.Get(page0 + i);
        if (!h.known) {
            out.why = "hard?";
            return;
        }
        if (h.tick && !ready(h.tick)) {
            if (!out.blocked++) {
                out.blocker = h.seq;
                out.at = (page0 + i) << 12;
            }
        }
    }
    if (out.blocked) {
        out.why = "hard";
        return;
    }
    // 2. A page whose last upload is unfinished: guest memory is that upload, the copies
    //    recorded since are missing.  Any other page: the arena lacks the unfinished copies.
    const U first = log.head >= Log::Size ? log.head - Log::Size + 1 : 1; // oldest kept
    U from = log.head + 1;
    for (U i = 0; i < pages; ++i) {
        if (!info[i].wanted) continue;
        const auto u = uploads.Get(page0 + i);
        if (!u.known) {
            out.why = "upload?";
            return;
        }
        if (u.tick && !ready(u.tick)) {
            if (u.seq < first) {
                out.why = "upload old";
                return;
            }
            info[i].guest = true;
            info[i].seq = u.seq;
            from = std::min(from, u.seq);
            ++out.guest_pages;
            if (u.tick >= current_tick) out.fresh = true;
        }
    }
    // 3. Unfinished dispatches, decided before the arena is read.
    if (log.lost && !ready(log.lost)) {
        out.why = "lost";
        return;
    }
    U pending = log.head + 1;
    for (U k = log.head; k >= first; --k) {
        const auto& j = log.At(k);
        if (j.tick && ready(j.tick)) break;
        pending = k;
    }
    out.pending = log.head + 1 - pending;
    from = std::min(from, pending);
    // 4. Finished bytes.
    out.bytes.resize(out.total);
    auto* memory = Core::Memory::Instance();
    for (const auto& r : out.ranges) {
        for (U at = r.address; at < r.address + r.size;) {
            const U end = std::min(r.address + r.size, (at | 4095) + 1);
            B* to = out.bytes.data() + r.offset + (at - r.address);
            if (info[(at >> 12) - page0].guest) memory->CopySparseMemory(at, to, end - at);
            else std::memcpy(to, arena_data + (at - arena_base), end - at);
            at = end;
        }
    }
    // 5. The copies, in order.
    for (U k = from; k <= log.head; ++k) {
        const auto& j = log.At(k);
        if (!j.tick || !j.filled.load(std::memory_order_acquire)) {
            out.why = j.tick ? "unread" : "open";
            return;
        }
        if (j.hi <= lo || j.lo >= hi) continue;
        const bool exact = j.usable && !j.poisoned;
        for (U i = 0; i < j.n; ++i) {
            const auto& row = j.table[i];
            const U d = j.dst + j.Dst(row), size = j.Size(row);
            if (!size || d + size <= lo || d >= hi) continue;
            // First range that ends after d.
            auto q = std::upper_bound(out.ranges.begin(), out.ranges.end(), d,
                                      [](U value, const Range& r) { return value < r.address + r.size; });
            for (; q != out.ranges.end() && q->address < d + size; ++q) {
                U at = std::max(d, q->address);
                const U stop = std::min(d + size, q->address + q->size);
                while (at < stop) {
                    const U end = std::min(stop, (at | 4095) + 1);
                    const auto& page = info[(at >> 12) - page0];
                    if (page.guest ? k >= page.seq : k >= pending) {
                        if (!exact) {
                            out.why = j.poisoned ? "source" : "big";
                            return;
                        }
                        std::memcpy(out.bytes.data() + q->offset + (at - q->address),
                                    j.data.data() + j.at[i] + (at - d), end - at);
                        ++out.applied;
                    }
                    at = end;
                }
            }
        }
    }
    out.valid = true;
    out.why = "ok";
    ++counters.valid;
}

inline void Used(const Result& out, U tick_ms, U us) {
    ++counters.used;
    if (counters.used <= 600 || !(counters.used & 63))
        std::printf("XsRead425 tick=%llu used=%llu bytes=%llu ranges=%zu pages=%llu guest=%llu fresh=%d "
                    "pending=%llu applied=%llu us=%llu calls=%llu\n",
                    (unsigned long long)tick_ms, (unsigned long long)counters.used,
                    (unsigned long long)out.total, out.ranges.size(), (unsigned long long)out.pages,
                    (unsigned long long)out.guest_pages, int(out.fresh), (unsigned long long)out.pending,
                    (unsigned long long)out.applied, (unsigned long long)us,
                    (unsigned long long)counters.calls);
}
inline void Missed(const Result& out, U tick_ms, bool waiting) {
    static U lines = 0;
    if (++lines <= 600 || !(lines & 63))
        std::printf("XsRead425 tick=%llu missed=%s kind=%c shader=%08llx size=%llu blocked=%llu at=%llx first=%llx+%llu wait=%d ranges=%zu pages=%llu guest=%llu pending=%llu "
                    "calls=%llu valid=%llu\n",
                    (unsigned long long)tick_ms, out.why, out.blocker ? char(out.blocker & 255) : '-',
                    (unsigned long long)(out.blocker >> 8 & 0xffffffffu), (unsigned long long)(out.blocker >> 40 << 2),
                    (unsigned long long)out.blocked, (unsigned long long)out.at,
                    (unsigned long long)(out.ranges.empty() ? 0 : out.ranges.front().address),
                    (unsigned long long)(out.ranges.empty() ? 0 : out.ranges.front().size),
                    int(waiting), out.ranges.size(),
                    (unsigned long long)out.pages, (unsigned long long)out.guest_pages,
                    (unsigned long long)out.pending, (unsigned long long)counters.calls,
                    (unsigned long long)counters.valid);
}

/// Proof run: `arena_data` now holds what the GPU delivered.
inline void Compare(const Result& out, const B* arena_data, U arena_base, U tick_ms, U waited_us,
                    bool waiting) {
    if (!out.valid) return;
    ++counters.compared;
    U differ = 0, first_at = 0;
    for (const auto& r : out.ranges) {
        const B* gpu = arena_data + (r.address - arena_base);
        const B* cpu = out.bytes.data() + r.offset;
        if (!std::memcmp(gpu, cpu, r.size)) continue;
        for (U i = 0; i < r.size; ++i) {
            if (gpu[i] == cpu[i]) continue;
            if (!differ) first_at = r.address + i;
            ++differ;
        }
    }
    if (differ) {
        ++counters.bad_calls;
        counters.bad_bytes += differ;
    }
    std::printf("XsRead425 tick=%llu check=%llu differ=%llu at=%llx wait=%d bytes=%llu ranges=%zu pages=%llu "
                "guest=%llu pending=%llu applied=%llu waited=%llu calls=%llu valid=%llu wrong=%llu\n",
                (unsigned long long)tick_ms, (unsigned long long)counters.compared,
                (unsigned long long)differ, (unsigned long long)first_at, int(waiting),
                (unsigned long long)out.total, out.ranges.size(), (unsigned long long)out.pages,
                (unsigned long long)out.guest_pages, (unsigned long long)out.pending,
                (unsigned long long)out.applied, (unsigned long long)waited_us,
                (unsigned long long)counters.calls, (unsigned long long)counters.valid,
                (unsigned long long)counters.bad_calls);
}
} // namespace Read425
