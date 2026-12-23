// SPDX-License-Identifier: GPL-3.0-or-later
// Ports 2026-12-08 (Bloodborne-Ports-20261208): patches on the game's own code (Bloodborne 1.09), from visy
// bloodborne_pc_windows_port 0.8.1. Offsets are image offsets; every site is compared byte for byte first and a
// site that differs is left alone with a log line.
//  - respawn (BB_FAST_RESPAWN, visy 06d): the death respawn's loading screen holds at least 12 s (rodata float
//    12.0f at +0x49280C8, one rip-relative reader at +0x1938B68); now 2 s. Loading itself is unchanged.
//  - load_speed (BB_LOAD_PARTS_BUDGET, visy 06a): the MapInsBlock update (+0x15934D0) walks a block's map parts 20
//    per call (two `mov r14d, 0x14`); a lamp warp to Cathedral Ward spends ~300 loading-screen frames in that crawl.
//    While the loading screen is up (NowLoading request byte +0x556286B) the budget is load_parts (128); in the world 20.
//  - fast_inflate (BB_FAST_INFLATE, visy 06b): the game's own zlib 1.2.3 inflate (+0x2067AC0) is most of a map load's
//    CPU time on the resource threads. Its four entry points jump to hooks that step a zlib-ng 2.3.3 stream next to
//    the game's own one (same output: the deflate format fixes the bytes). zlib-ng: zlib licence,
//    zlib-ng/src/zlib-ng-2.3.3/LICENSE.md.
#include "ahead483.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <mutex>
#include <vector>
#include <windows.h>
#include "bb_port_fixes.h"
#include "play374.h"
#include "model411.h"
#include "history378.h"
#include <atomic>
extern "C" bool xs_history_clear(std::uint64_t);
extern "C" int runtime_memory_is_mapped(uintptr_t, std::uint64_t);
extern "C" const char* runtime_thread_current_name(void);
#include <zlib-ng.h>

namespace {
using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

u8* g_image = nullptr;
u64 g_size = 0;

bool Matches(u64 off, const u8* bytes, size_t n) {
    return off + n <= g_size && std::memcmp(g_image + off, bytes, n) == 0;
}

// ---- respawn ----
constexpr u64 kRespawnReader = 0x1938b68, kRespawnFloat = 0x49280c8;
constexpr float kRespawnSeconds = 2.0f;

void FastRespawn() {
    bool reader = false;
    if (kRespawnReader + 16 <= g_size) {
        for (u64 i = 0; i <= 8 && !reader; ++i) {
            std::int32_t disp;
            std::memcpy(&disp, g_image + kRespawnReader + i, 4);
            reader = kRespawnReader + i + 4 + std::int64_t(disp) == kRespawnFloat; // movss/mov reg,[rip+disp]
        }
    }
    static const u8 k12[] = {0x00, 0x00, 0x40, 0x41}; // 12.0f
    if (!reader || !Matches(kRespawnFloat, k12, 4)) {
        std::fprintf(stderr, "Port fix respawn: NOT applied, this executable differs at +0x%llx or +0x%llx\n",
                     (unsigned long long)kRespawnReader, (unsigned long long)kRespawnFloat);
        return;
    }
    std::memcpy(g_image + kRespawnFloat, &kRespawnSeconds, 4);
    std::fprintf(stderr, "Port fix respawn: death respawn loading screen hold %.1f s (the game's 12 s)\n",
                 double(kRespawnSeconds));
}

// ---- map parts budget on the loading screen ----
constexpr u64 kFn = 0x15934d0, kFnEnd = 0x1593e4d;
constexpr u64 kNowLoadingRequested = 0x556286b;
constexpr u64 kSite1 = 0x1593764, kSite2 = 0x1593773;
constexpr u32 kGame = 0x14;
u32 kLoading = 128; // BbPortFixes::LoadParts(), set in PartsBudget
const u8 kLoad[] = {0x41, 0xbe, 0x14, 0x00, 0x00, 0x00}; // mov r14d, 0x14

bool CheckSites() {
    if (kNowLoadingRequested >= g_size || !Matches(kSite1, kLoad, sizeof kLoad) || !Matches(kSite2, kLoad, sizeof kLoad)) {
        return false;
    }
    int n = 0;
    for (u64 p = kFn; p + 5 <= kFnEnd; ++p) {
        const u8 b = g_image[p];
        if (b >= 0xb8 && b <= 0xbf && g_image[p + 1] == 0x14 && g_image[p + 2] == 0 && g_image[p + 3] == 0 &&
            g_image[p + 4] == 0) {
            ++n;
        }
    }
    return n == 2;
}

bool WriteImm(u64 off, u32 v) {
    u8* at = g_image + off;
    DWORD old = 0;
    if (!VirtualProtect(at, 4, PAGE_EXECUTE_READWRITE, &old)) {
        return false;
    }
    std::memcpy(at, &v, 4); // a torn fetch mixes bytes of 20 and of 4096: both valid budgets
    VirtualProtect(at, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, 4);
    return true;
}

// write=false (load_speed=0): only times the loading screens, for comparing with the switch on.
void PartsPoller(bool write) {
    bool up = false;
    int logged = 0;
    ULONGLONG since = GetTickCount64();
    for (;;) {
        Sleep(4);
        const bool now = *reinterpret_cast<volatile const u8*>(g_image + kNowLoadingRequested) != 0;
        if (now == up) {
            continue;
        }
        up = now;
        const u32 value = up ? kLoading : kGame;
        if (write && !(WriteImm(kSite1 + 2, value) && WriteImm(kSite2 + 2, value))) {
            std::fprintf(stderr, "Port fix load_speed: code write failed (%lu): stopped\n", GetLastError());
            WriteImm(kSite1 + 2, kGame);
            WriteImm(kSite2 + 2, kGame);
            return;
        }
        const ULONGLONG at = GetTickCount64();
        if (logged < 400) {
            ++logged;
            std::fprintf(stderr, "Port fix load_speed: loading screen %s at %llu ms after %llu ms: map parts budget %u\n",
                         up ? "up" : "gone", static_cast<unsigned long long>(at),
                         static_cast<unsigned long long>(at - since), write ? value : kGame);
            std::fflush(stderr);
        }
        since = at;
    }
}

void PartsBudget(bool write) {
    if (!CheckSites()) {
        std::fprintf(stderr, "Port fix load_speed: NOT applied, the budget loads at +0x15934d0 differ\n");
        return;
    }
    kLoading = BbPortFixes::LoadParts();
    if (write) {
        std::fprintf(stderr, "Port fix load_speed: %u map parts per frame while the loading screen is up (the game's 20)\n",
                     kLoading);
    } else {
        std::fprintf(stderr, "Port fix load_speed: off, loading screens only timed\n");
    }
    std::thread(PartsPoller, write).detach();
}

// ---- fast inflate (zlib-ng behind the game's zlib 1.2.3) ----
#define PORTS_SYSV __attribute__((sysv_abi))
// The game's z_stream (PS4 LP64 layout, 0x70 bytes); `reserved` (+0x68) is never touched by zlib 1.2.3 and holds
// the zlib-ng stream (bit 0: raw deflate).
struct GuestZ {
    const u8* next_in;
    u32 avail_in;
    u32 pad0;
    u64 total_in;
    u8* next_out;
    u32 avail_out;
    u32 pad1;
    u64 total_out;
    const char* msg;
    void* state;
    void* zalloc;
    void* zfree;
    void* opaque;
    std::int32_t data_type;
    std::int32_t pad2;
    u64 adler;
    u64 reserved;
};
static_assert(sizeof(GuestZ) == 0x70 && offsetof(GuestZ, state) == 0x38 && offsetof(GuestZ, reserved) == 0x68);
constexpr int kRawBits = -15, kZlibBits = 15;
constexpr u64 kReset = 0x2067850, kInit2 = 0x2067900, kInflate = 0x2067ac0, kEnd = 0x20697c0;

class ZngPool {
public:
    explicit ZngPool(int bits) : bits_(bits) {}
    zng_stream* Acquire() {
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (!free_.empty()) {
                zng_stream* s = free_.back();
                free_.pop_back();
                return s;
            }
        }
        zng_stream* s = new zng_stream;
        std::memset(s, 0, sizeof(*s));
        if (zng_inflateInit2(s, bits_) != Z_OK) {
            delete s;
            return nullptr;
        }
        return s;
    }
    void Release(zng_stream* s) {
        if (zng_inflateReset(s) == Z_OK) {
            std::lock_guard<std::mutex> lk(mu_);
            if (free_.size() < 64) {
                free_.push_back(s);
                return;
            }
        }
        zng_inflateEnd(s);
        delete s;
    }

private:
    int bits_;
    std::mutex mu_;
    std::vector<zng_stream*> free_;
};
ZngPool g_pool_zlib{kZlibBits}, g_pool_raw{kRawBits};
ZngPool& PoolOf(u64 tagged) {
    return (tagged & 1) ? g_pool_raw : g_pool_zlib;
}
zng_stream* StreamOf(u64 tagged) {
    return reinterpret_cast<zng_stream*>(tagged & ~u64(3));
}
std::atomic<u64> g_streams{0}, g_calls{0}, g_in{0}, g_out{0};

using InitFn = std::int64_t(PORTS_SYSV*)(GuestZ*, std::int32_t, const char*, std::int32_t);
using InflateFn = std::int64_t(PORTS_SYSV*)(GuestZ*, std::int32_t);
using OneFn = std::int64_t(PORTS_SYSV*)(GuestZ*);
InitFn g_init = nullptr;
InflateFn g_inflate = nullptr;
OneFn g_reset = nullptr, g_end = nullptr;

PORTS_SYSV std::int64_t InitHook(GuestZ* z, std::int32_t bits, const char* version, std::int32_t size) {
    if (z) {
        z->reserved = 0;
    }
    const std::int64_t rc = g_init(z, bits, version, size);
    const bool raw = bits == kRawBits;
    if (rc == 0 && z && z->state && (raw || bits == kZlibBits) &&
        (!Play366::conditional || (*reinterpret_cast<volatile const u8*>(g_image+kNowLoadingRequested)==0 &&
         Play366::Choose(raw)))) {
        if (zng_stream* s = (raw ? g_pool_raw : g_pool_zlib).Acquire()) {
            z->reserved = reinterpret_cast<u64>(s) | (raw ? 1 : 0);
            g_streams.fetch_add(1, std::memory_order_relaxed);
        }
    }
    return rc;
}

PORTS_SYSV std::int64_t InflateHook(GuestZ* z, std::int32_t flush) {
    // The current inflate call owns the output until it returns to the game.
    // Never follow a pointer from an earlier or a subsequent output chunk.
    const auto* out483=z && !z->total_out ? z->next_out : nullptr;
    const unsigned available483=out483?z->avail_out:0;
    if (!z || !z->reserved || !z->state) {
        const auto before407=z?z->total_out:0;
        const bool observe450=z && Play366::post && Play366::conditional;
        const auto start450=observe450?Play366::Clock():0;
        const auto rc407=g_inflate(z, flush);
        if(observe450)Play366::Observe(z->total_out>=before407?z->total_out-before407:0,start450);
        if(out483)Ahead483::output(out483,available483,z->next_out,z->total_out,int(rc407));
        if(rc407==1 && z)Load407::Finish(reinterpret_cast<u64>(z->next_out),z->total_out,z->total_in,z->adler,before407!=0);
        return rc407;
    }
    zng_stream* s = StreamOf(z->reserved);
    s->next_in = z->next_in;
    s->avail_in = z->avail_in;
    s->next_out = z->next_out;
    s->avail_out = z->avail_out;
    const int rc = zng_inflate(s, flush);
    const u64 in = z->avail_in - s->avail_in, out = z->avail_out - s->avail_out;
    z->total_in += in;
    z->total_out += out;
    z->next_in = s->next_in;
    z->avail_in = s->avail_in;
    z->next_out = s->next_out;
    z->avail_out = s->avail_out;
    z->msg = s->msg;
    if(out483)Ahead483::output(out483,available483,z->next_out,z->total_out,rc);
    if(rc==Z_STREAM_END)Load407::Finish(reinterpret_cast<u64>(z->next_out),z->total_out,z->total_in,s->adler,z->total_out!=out);
    if(!Play366::conditional || !(z->reserved&1))z->adler = s->adler;
    if(Play366::conditional){
        z->data_type=s->data_type;
        Play366::Count(in, out, rc);
        return rc;
    }
    g_in.fetch_add(in, std::memory_order_relaxed);
    g_out.fetch_add(out, std::memory_order_relaxed);
    const u64 n = g_calls.fetch_add(1, std::memory_order_relaxed) + 1;
    if ((n & (n - 1)) == 0 && n >= 1024) {
        std::fprintf(stderr, "Port fix fast_inflate: %llu streams, %llu calls, %llu MiB in, %llu MiB out\n",
                     (unsigned long long)g_streams.load(), (unsigned long long)n, (unsigned long long)(g_in.load() >> 20),
                     (unsigned long long)(g_out.load() >> 20));
        std::fflush(stderr);
    }
    return rc;
}

PORTS_SYSV std::int64_t ResetHook(GuestZ* z) {
    const std::int64_t rc = g_reset(z);
    if (z && z->reserved && rc == 0) {
        zng_inflateReset(StreamOf(z->reserved));
    }
    return rc;
}

PORTS_SYSV std::int64_t EndHook(GuestZ* z) {
    if (z && z->reserved && z->state) {
        PoolOf(z->reserved).Release(StreamOf(z->reserved));
        z->reserved = 0;
    }
    return g_end(z);
}

// Jump stubs within +-2 GiB of the image: entry `jmp rel32` -> stub `jmp [rip]` -> hook; the trampoline runs the
// copied whole instructions (position independent) and jumps back.
u8* AllocNear(size_t bytes) {
    const u64 lo = reinterpret_cast<u64>(g_image), hi = lo + g_size;
    for (u64 d = 0x10000; d < 0x70000000; d += 0x10000) {
        for (u64 at : {(hi + d + 0xffff) & ~u64(0xffff), lo > d + 0x10000 ? (lo - d) & ~u64(0xffff) : 0}) {
            if (!at) {
                continue;
            }
            if (void* p = VirtualAlloc(reinterpret_cast<void*>(at), bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)) {
                return static_cast<u8*>(p);
            }
        }
    }
    return nullptr;
}

// Bloodborne 1.09 keeps the pixel registers eight bytes into the shader payload.
// A stage can exist with no payload. Select the existing absent-stage path before
// caching it, since the caller also reads the payload after the GNM call.
// Only the local stage selection changes. Never clear the game's shader object.
std::atomic<LONG*> pixelMisses{nullptr};
bool InstallPixelStageGuard() {
    constexpr u64 select = 0x26bc378, bind = 0x26ce394, unbind = 0x26ce492;
    constexpr u8 load[] = {0x49,0x8b,0x84,0x24,0x68,0x1e,0,0};
    constexpr u8 save[] = {0x48,0x89,0x85,0xe0,0xfe,0xff,0xff};
    constexpr u8 check[] = {0x4d,0x85,0xe4,0x0f,0x84,0xf5,0,0,0};
    constexpr u8 empty[] = {0x31,0xf6,0x4c,0x89,0xf7,0xe8,0x24,0x6f,0x9a,0xfe};
    constexpr u8 regs[] = {0x49,0x8b,0xb5,0,1,0,0,0x48,0x83,0xc6,8};
    constexpr u8 direct[] = {0x49,0x8b,0xb4,0x24,0,1,0,0,0x48,0x83,0xc6,8};
    if (!Matches(select,load,sizeof load) || !Matches(select+sizeof load,save,sizeof save) ||
        !Matches(bind,check,sizeof check) || !Matches(unbind,empty,sizeof empty) ||
        !Matches(0x26bcf1c,regs,sizeof regs) || !Matches(0x26ce52f,direct,sizeof direct))
        return false;

    // The four cached draws all take their selection from this stack local.
    // Replay the load, then normalize only a non-null stage with a null payload.
    constexpr u8 cached[] = {
        0x48,0x85,0xc0, 0x74,19,                 // test rax,rax / jz resume
        0x48,0x83,0xb8,0,1,0,0,0, 0x75,9,       // cmp qword [rax+100h],0 / jne resume
        0xf0,0xff,0x05,0,0,0,0,                 // lock inc dword [rip+cachedMisses]
        0x31,0xc0                                // xor eax,eax
    };
    // The independent bind has its own null branch. Leave r12 untouched.
    constexpr u8 standalone[] = {
        0x4d,0x85,0xe4, 0x74,23,                 // test r12,r12 / jz missing (no count)
        0x49,0x83,0xbc,0x24,0,1,0,0,0, 0x74,5   // cmp qword [r12+100h],0 / je count
    };
    // Counters live on a separate non-executable page. No callbacks or file IO on draws.
    auto* page = AllocNear(0x2000);
    if (!page) return false;
    auto* second = page + 64;
    std::memcpy(page,load,sizeof load);
    std::memcpy(page+sizeof load,cached,sizeof cached);
    std::memcpy(second,standalone,sizeof standalone);
    auto jump = [](u8* out, const u8* from, const u8* to) {
        const auto delta = reinterpret_cast<std::intptr_t>(to) -
                           reinterpret_cast<std::intptr_t>(from+5);
        if (delta < INT32_MIN || delta > INT32_MAX) return false;
        const auto offset = static_cast<std::int32_t>(delta);
        out[0] = 0xe9;
        std::memcpy(out+1,&offset,sizeof offset);
        return true;
    };
    auto* resume = page+sizeof load+sizeof cached;
    auto* valid = second+sizeof standalone;
    auto* counters = page+0x1000;
    auto* countDirect = valid+5;
    constexpr u8 increment[] = {0xf0,0xff,0x05,0,0,0,0};
    std::memcpy(countDirect,increment,sizeof increment);
    auto* missing = countDirect+sizeof increment;
    const auto dispCached = static_cast<std::int32_t>(counters-(resume-2));
    const auto dispDirect = static_cast<std::int32_t>(counters+sizeof(LONG)-missing);
    std::memcpy(resume-6,&dispCached,sizeof dispCached);
    std::memcpy(missing-4,&dispDirect,sizeof dispDirect);
    u8 entry[sizeof load], other[sizeof check];
    std::memset(entry,0x90,sizeof entry);
    std::memset(other,0x90,sizeof other);
    DWORD old = 0;
    // Validate every displacement and finalize both targets before changing the image.
    if (!jump(resume,resume,g_image+select+sizeof load) ||
        !jump(valid,valid,g_image+bind+sizeof check) ||
        !jump(missing,missing,g_image+unbind) ||
        !jump(entry,g_image+select,page) || !jump(other,g_image+bind,second) ||
        !VirtualProtect(page,0x1000,PAGE_EXECUTE_READ,&old) ||
        !FlushInstructionCache(GetCurrentProcess(),page,0x1000)) {
        VirtualFree(page,0,MEM_RELEASE);
        return false;
    }
    std::memcpy(g_image+select,entry,sizeof entry);
    std::memcpy(g_image+bind,other,sizeof other);
    pixelMisses.store(reinterpret_cast<LONG*>(counters),std::memory_order_release);
    return true;
}

// FX initialization layout and original ABI verified in the 1.09 executable.
// Source of the three call sites: deadinside28/bloodborne_pc (see history378.h).
static DWORD startup_tid;
static bool history_enabled=true;
static std::atomic<unsigned> history_ok{0},history_bypass{0};
using ClearCall=void(PORTS_SYSV *)(void*,void*,void*,const float*);
void PORTS_SYSV HistoryClear(void* context,void* state,void* texture,const float* color) {
    const bool on_main=GetCurrentThreadId()==startup_tid;
    XsHistory::Descriptor words{};
    XsHistory::Color rgba{};
    const auto source=reinterpret_cast<uintptr_t>(texture);
    u64 address=0;
    if(on_main && source && color && source<=UINTPTR_MAX-16-sizeof(words) &&
       runtime_memory_is_mapped(source+16,sizeof(words))) {
        std::memcpy(words.data(),reinterpret_cast<const void*>(source+16),sizeof(words));
        std::memcpy(rgba.data(),color,sizeof(rgba));
        address=XsHistory::Target(words,rgba);
        if(history_enabled && address && runtime_memory_is_mapped(address,XsHistory::bytes)
           && xs_history_clear(address)) {
            const unsigned n=1+history_ok.fetch_add(1,std::memory_order_relaxed);
            if(n<=96||!(n&63))std::fprintf(stderr,
                "XsHistory tick=%llu private=%u addr=%#llx size=%u thread=%s\n",
                static_cast<unsigned long long>(GetTickCount64()),n,static_cast<unsigned long long>(address),
                unsigned(XsHistory::bytes),runtime_thread_current_name());
            return;
        }
    }
    const unsigned n=1+history_bypass.fetch_add(1,std::memory_order_relaxed);
    if(n<=12 || !(n&63))std::fprintf(stderr,
        "XsHistory tick=%llu native=%u main=%d thread=%s layout=%x,%x,%x,%x,%x,%x,%x,%x,%x,%x,%x zero=%d\n",
        static_cast<unsigned long long>(GetTickCount64()),n,int(on_main),runtime_thread_current_name(),
        words[0],words[1],words[2],words[3],words[4],words[5],words[6],words[7],words[8],words[9],words[10],int(address!=0));
    reinterpret_cast<ClearCall>(g_image+XsHistory::clear)(context,state,texture,color);
}

#include "registration415.inc"
void InstallHistoryReset() {
    if(!XsHistory::Match(g_image,g_size) || !CheckSites()) {
        std::fprintf(stderr,"XsHistory: keeping original initialization (different executable)\n");
        return;
    }
    if(const auto* dir=std::getenv("BB_GPU_USER_DIR")) {
        if(auto* f=std::fopen((std::string(dir)+"\\fx-clear.txt").c_str(),"rb")) {
            history_enabled=std::fgetc(f)!='0';
            std::fclose(f);
        }
    }
    startup_tid=GetCurrentThreadId();
    auto* entry=AllocNear(0x1000);
    if(!entry) {
        std::fprintf(stderr,"XsHistory: unavailable, no local entry\n");
        return;
    }
    std::int32_t delta[3]{};
    unsigned n=0;
    for(auto pos:XsHistory::calls) {
        auto rel=std::int64_t(reinterpret_cast<uintptr_t>(entry))-
                 std::int64_t(reinterpret_cast<uintptr_t>(g_image+pos+5));
        if(rel<INT32_MIN || rel>INT32_MAX) {
            VirtualFree(entry,0,MEM_RELEASE);return;
        }
        delta[n++]=std::int32_t(rel);
    }
    // Single read-only jump destination for three validated direct calls.
    // Populate before publishing any of them. No writes to installed files.
    const unsigned char indirect[]={0xff,0x25,0,0,0,0};
    std::memcpy(entry,indirect,sizeof(indirect));
    const ClearCall target=&HistoryClear;
    static_assert(sizeof(target)==8);
    std::memcpy(entry+sizeof(indirect),&target,sizeof(target));
    if(Load407::Mode()){
        const Finish415 first=&Record415;
        std::memcpy(entry+64,indirect,sizeof(indirect));
        std::memcpy(entry+70,&first,sizeof(first));
    }
    DWORD old=0;
    if(!VirtualProtect(entry,0x1000,PAGE_EXECUTE_READ,&old) ||
       !FlushInstructionCache(GetCurrentProcess(),entry,0x1000)) {
        VirtualFree(entry,0,MEM_RELEASE);return;
    }
    extra412=entry+64;
    n=0;
    for(auto pos:XsHistory::calls) {
        std::memcpy(g_image+pos+1,delta+n,4);
        ++n;
    }
    FlushInstructionCache(GetCurrentProcess(),g_image+XsHistory::calls[0],0x41);
    std::fprintf(stderr,"XsHistory: verified three sites, isolated clears=%u\n",unsigned(history_enabled));
}

struct Site {
    u64 off;
    std::vector<u8> prologue; // whole instructions checked; the first `copy` bytes are moved
    size_t copy;
    const void* hook;
    void** original;
};

void FastInflate() {
    Site sites[] = {
        {kReset, {0xb8, 0xfe, 0xff, 0xff, 0xff, 0x48, 0x85, 0xff}, 5, reinterpret_cast<const void*>(&ResetHook),
         reinterpret_cast<void**>(&g_reset)},
        {kInit2, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x56, 0x53, 0x41, 0x89, 0xf6, 0x48, 0x89, 0xfb}, 6,
         reinterpret_cast<const void*>(&InitHook), reinterpret_cast<void**>(&g_init)},
        {kInflate, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x88,
                    0x00, 0x00, 0x00}, 6, reinterpret_cast<const void*>(&InflateHook), reinterpret_cast<void**>(&g_inflate)},
        {kEnd, {0x55, 0x48, 0x89, 0xe5, 0x53, 0x50, 0x48, 0x89, 0xfb}, 5, reinterpret_cast<const void*>(&EndHook),
         reinterpret_cast<void**>(&g_end)},
    };
    for (const Site& s : sites) { // all four or none: a half-hooked set would step a stream the game did not make
        if (!Matches(s.off, s.prologue.data(), s.prologue.size())) {
            std::fprintf(stderr, "Port fix fast_inflate: NOT applied, the game's zlib differs at +0x%llx\n",
                         (unsigned long long)s.off);
            return;
        }
    }
    u8* stubs = AllocNear(0x10000);
    if (!stubs) {
        std::fprintf(stderr, "Port fix fast_inflate: NOT applied, no memory near the image for jump stubs\n");
        return;
    }
    for (size_t i = 0; i < 4; ++i) {
        const u64 at = reinterpret_cast<u64>(g_image + sites[i].off + 5);
        const std::int64_t rel = std::int64_t(reinterpret_cast<u64>(stubs + i * 64)) - std::int64_t(at);
        if (rel != std::int32_t(rel)) {
            VirtualFree(stubs, 0, MEM_RELEASE);
            std::fprintf(stderr, "Port fix fast_inflate: NOT applied, jump stubs out of reach\n");
            return;
        }
    }
    for (size_t i = 0; i < 4; ++i) {
        const Site& s = sites[i];
        u8* stub = stubs + i * 64;
        u8* tramp = stub + 16;
        const u64 hook = reinterpret_cast<u64>(s.hook), back = reinterpret_cast<u64>(g_image + s.off + s.copy);
        stub[0] = 0xff; stub[1] = 0x25; std::memset(stub + 2, 0, 4); std::memcpy(stub + 6, &hook, 8);
        std::memcpy(tramp, g_image + s.off, s.copy);
        tramp[s.copy] = 0xff; tramp[s.copy + 1] = 0x25; std::memset(tramp + s.copy + 2, 0, 4);
        std::memcpy(tramp + s.copy + 6, &back, 8);
        *s.original = tramp;
    }
    DWORD old = 0;
    VirtualProtect(stubs, 0x10000, PAGE_EXECUTE_READ, &old);
    FlushInstructionCache(GetCurrentProcess(), stubs, 0x10000);
    for (size_t i = 0; i < 4; ++i) { // the image is still writable here (before probe.c sets its protections)
        u8* at = g_image + sites[i].off;
        const std::int32_t rel = std::int32_t(std::int64_t(reinterpret_cast<u64>(stubs + i * 64)) -
                                              std::int64_t(reinterpret_cast<u64>(at + 5)));
        at[0] = 0xe9;
        std::memcpy(at + 1, &rel, 4);
        std::memset(at + 5, 0x90, sites[i].copy - 5);
    }
    if(Play366::conditional){
        std::fprintf(stderr,"XsPack: enabling %s for dense gameplay streams only\n",zlibng_version());
        return;
    }
    std::fprintf(stderr, "Port fix fast_inflate: zlib-ng %s behind the game's inflate (stubs at %p)\n", zlibng_version(),
                 static_cast<void*>(stubs));
}
} // namespace

extern "C" int xs_pixel_misses(unsigned* cached, unsigned* direct) {
    auto* counts = pixelMisses.load(std::memory_order_acquire);
    if (!counts) return 0;
    *cached = static_cast<unsigned>(InterlockedCompareExchange(counts,0,0));
    *direct = static_cast<unsigned>(InterlockedCompareExchange(counts+1,0,0));
    return 1;
}

// probe.c, after the patch file and before the image's protections are set (rodata still writable).
extern "C" void bb_ports_guest_install(unsigned char* image, uint64_t size) {
    Ahead483::init();
    g_image = image;
    g_size = size;
    std::fprintf(stderr, "Pixel stage guard: %s\n",
                 CheckSites() && InstallPixelStageGuard() ? "active" : "unavailable");
    InstallHistoryReset();
    if(Load407::Mode())std::fprintf(stderr,"XsModel411 hook=%u mode=%d\n",unsigned(Install411()),Load407::Mode());
    if (BbPortFixes::On(BbPortFixes::RespawnBit)) {
        FastRespawn();
    }
    Play366::conditional=!BbPortFixes::On(BbPortFixes::FastInflateBit);
    if (!Play366::conditional || (Play366::Enabled() && CheckSites())) {
        FastInflate();
    }
}

// probe.c, after the protections: threads that change code while the game runs.
extern "C" void bb_ports_guest_start(void) {
    if (g_image) {
        PartsBudget(BbPortFixes::On(BbPortFixes::LoadSpeedBit));
    }
}
