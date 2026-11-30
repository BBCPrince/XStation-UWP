// XStation (2026-11-28): Bloodborne's lite texture pack made on the console (see bb_lite.h). C++ port of
// tools/bb_lite.py + the BND4/DCX readers of tools/fs_files.py; the TPF, BND4 and BHF4/BDF4 layouts it writes are the
// Python's byte for byte. Only the DCX deflate streams differ (miniz instead of zlib), so the PC check
// (tools/pkgtest bblitetest + tools/bb_lite_compare.py) compares the files with their DCX layers inflated.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "bb_lite.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

#include "third_party/miniz/miniz.h"

namespace {

using Bytes = std::vector<uint8_t>;
[[noreturn]] void fail(const std::string& why) { throw std::runtime_error(why); }
std::string Narrow(const std::wstring& w) {
    std::string s;
    for (wchar_t c : w) s += c < 128 ? char(c) : '?';
    return s;
}

constexpr int kDrop = 2;       // mip levels dropped (bb_lite.py --drop)
constexpr int kMinSide = 64;   // never below this many pixels (--min)
constexpr const wchar_t* kFolders[] = {L"chr", L"parts", L"obj", L"map"};  // --only chr,parts,obj,map
constexpr int kDeflateProbes = 128;  // miniz level 6 (zlib's default); bb_lite.py used zlib level 9

int BlockBytes(uint32_t dxgi) {
    switch (dxgi) {
        case 71: case 72: case 80: case 81: return 8;
        case 74: case 75: case 77: case 78: case 83: case 84: case 95: case 96: case 98: case 99: return 16;
        default: return 0;
    }
}

uint64_t LevelBytes(int w, int h, int m, int bpb) {
    const int64_t bw = std::max<int64_t>(1, (std::max(1, w >> m) + 3) / 4);
    const int64_t bh = std::max<int64_t>(1, (std::max(1, h >> m) + 3) / 4);
    return uint64_t((bw + 7) / 8 * 8) * uint64_t((bh + 7) / 8 * 8) * uint64_t(bpb);
}

uint32_t LE32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
int16_t LE16s(const uint8_t* p) { int16_t v; memcpy(&v, p, 2); return v; }
void PutLE32(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }
void PutLE16(uint8_t* p, int16_t v) { memcpy(p, &v, 2); }
uint32_t BE32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
void PutBE32(uint8_t* p, uint32_t v) { p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v); }

struct Endian {
    bool big = false;
    uint64_t Get(const uint8_t* p, int n) const {
        uint64_t v = 0;
        for (int i = 0; i < n; ++i) v |= uint64_t(p[big ? n - 1 - i : i]) << (8 * i);
        return v;
    }
    void Put(uint8_t* p, int n, uint64_t v) const {
        for (int i = 0; i < n; ++i) p[big ? n - 1 - i : i] = uint8_t(v >> (8 * i));
    }
};

struct Stats {
    uint64_t textures = 0, shrunk = 0, before = 0, after = 0;
    std::map<std::string, uint64_t> skipped;
    void Skip(const std::string& why) { ++skipped[why]; }
    void Add(const Stats& o) {
        textures += o.textures; shrunk += o.shrunk; before += o.before; after += o.after;
        for (const auto& [k, v] : o.skipped) skipped[k] += v;
    }
};

// shrink_tpf: true (and `out`) when a texture changed.
bool ShrinkTpf(const uint8_t* t, size_t n, Bytes& out, Stats& st) {
    if (n < 0x10 || memcmp(t, "TPF\0", 4) || t[0x0c] != 4) return false;
    const int32_t count = (int32_t)LE32(t + 8);
    if (count < 0 || 0x10 + uint64_t(count) * 0x24 > n) { st.Skip("bad tpf"); return false; }
    uint64_t first = n;
    for (int i = 0; i < count; ++i) first = std::min<uint64_t>(first, LE32(t + 0x10 + i * 0x24));
    if (count == 0) first = n;
    if (first < 0x10 + uint64_t(count) * 0x24 || first > n) { st.Skip("bad tpf"); return false; }
    Bytes head(t, t + first);
    std::vector<std::pair<const uint8_t*, size_t>> datas;
    bool changed = false;
    for (int i = 0; i < count; ++i) {
        const size_t e = 0x10 + size_t(i) * 0x24;
        const uint32_t off = LE32(t + e), size = LE32(t + e + 4);
        const int typ = t[e + 9], mips = t[e + 10];
        const int w = LE16s(t + e + 12), h = LE16s(t + e + 14);
        const uint32_t layers = LE32(t + e + 0x10), tile = LE32(t + e + 0x14), dxgi = LE32(t + e + 0x20);
        if (uint64_t(off) + size > n) { st.Skip("bad tpf"); return false; }
        const uint8_t* data = t + off;
        ++st.textures;
        st.before += size;
        const int bpb = BlockBytes(dxgi);
        int k = kDrop;
        while (k && ((w >> k) < kMinSide || (h >> k) < kMinSide || mips <= k)) --k;
        std::string why;
        if (!bpb) why = "format " + std::to_string(dxgi);
        else if (typ != 0 || layers != 1) why = "cube/array";
        else if (tile != 13) why = "tile mode " + std::to_string(tile);
        else {
            uint64_t total = 0;
            for (int m = 0; m < mips; ++m) total += LevelBytes(w, h, m, bpb);
            if (total != size) why = "unexpected size";
            else if (!k) why = "small";
        }
        if (!why.empty()) {
            st.Skip(why);
            datas.push_back({data, size});
            st.after += size;
            continue;
        }
        uint64_t cut = 0;
        for (int m = 0; m < k; ++m) cut += LevelBytes(w, h, m, bpb);
        PutLE16(&head[e + 12], int16_t(w >> k));
        PutLE16(&head[e + 14], int16_t(h >> k));
        head[e + 10] = uint8_t(mips - k);
        datas.push_back({data + cut, size_t(size - cut)});
        ++st.shrunk;
        st.after += size - cut;
        changed = true;
    }
    if (!changed) return false;
    out = std::move(head);
    for (int i = 0; i < count; ++i) {
        PutLE32(&out[0x10 + size_t(i) * 0x24], uint32_t(out.size()));
        PutLE32(&out[0x10 + size_t(i) * 0x24 + 4], uint32_t(datas[i].second));
        out.insert(out.end(), datas[i].first, datas[i].first + datas[i].second);
    }
    PutLE32(&out[4], uint32_t(out.size() - first));
    return true;
}

size_t FindIn(const uint8_t* b, size_t n, const char* tag, size_t limit) {
    for (size_t i = 0; i + 4 <= std::min(n, limit); ++i)
        if (!memcmp(b + i, tag, 4)) return i;
    return SIZE_MAX;
}

bool Process(const uint8_t* b, size_t n, Bytes& out, Stats& st);

// DCX (DFLT): the inner bytes, or false.
bool Undcx(const uint8_t* b, size_t n, Bytes& inner, size_t& start, size_t& dcs, Stats& st) {
    const size_t i = FindIn(b, n, "DCA\0", 512);
    dcs = FindIn(b, n, "DCS\0", 512);
    if (i == SIZE_MAX || dcs == SIZE_MAX || i + 8 > n || dcs + 12 > n) { st.Skip("dcx header"); return false; }
    start = i + BE32(b + i + 4);
    if (start > n) { st.Skip("dcx header"); return false; }
    inner.resize(BE32(b + dcs + 4));
    const size_t got = tinfl_decompress_mem_to_mem(inner.data(), inner.size(), b + start, n - start, TINFL_FLAG_PARSE_ZLIB_HEADER);
    if (got == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED || got != inner.size()) { st.Skip("dcx inflate"); return false; }
    return true;
}

// dcx_wrap: the original header (sizes updated) + the new bytes deflated with a zlib header.
Bytes DcxWrap(const Bytes& inner, const uint8_t* tmpl, size_t start, size_t dcs) {
    size_t compLen = 0;
    void* comp = tdefl_compress_mem_to_heap(inner.data(), inner.size(), &compLen, TDEFL_WRITE_ZLIB_HEADER | kDeflateProbes);
    if (!comp) fail("deflate failed");
    Bytes out(tmpl, tmpl + start);
    PutBE32(&out[dcs + 4], uint32_t(inner.size()));
    PutBE32(&out[dcs + 8], uint32_t(compLen));
    out.insert(out.end(), (const uint8_t*)comp, (const uint8_t*)comp + compLen);
    mz_free(comp);
    return out;
}

struct BndEntry { size_t compAt, uncAt, offAt; uint64_t off, comp; };
struct Bnd { Endian e; bool longOff = false; std::vector<BndEntry> ents; };

// The BND4 / BHF4 header (fs_files.bnd4's layout, as SoulsFormats).
bool ParseBnd(const uint8_t* b, size_t n, Bnd& d) {
    if (n < 0x40) return false;
    d.e.big = b[9] != 0;
    const int64_t count = (int32_t)d.e.Get(b + 0x0c, 4);
    const int64_t entrySize = (int64_t)d.e.Get(b + 0x20, 8);
    const int raw = b[0x31];
    const bool bitBig = !b[10];
    const bool reverse = bitBig || ((raw & 1) && !(raw & 0x80));
    int fmt = raw;
    if (!reverse) { fmt = 0; for (int i = 0; i < 8; ++i) if (raw & (1 << i)) fmt |= 1 << (7 - i); }
    d.longOff = (fmt & 0x10) != 0;
    if (count < 0 || entrySize <= 0 || entrySize > 0x1000) return false;
    for (int64_t k = 0; k < count; ++k) {
        size_t p = 0x40 + size_t(k) * size_t(entrySize) + 8;
        if (p + 8 + 8 + 8 > n) return false;
        BndEntry x{};
        x.compAt = p;
        x.comp = d.e.Get(b + p, 8); p += 8;
        x.uncAt = SIZE_MAX;
        if (fmt & 0x20) { x.uncAt = p; p += 8; }
        x.offAt = p;
        x.off = d.longOff ? d.e.Get(b + p, 8) : d.e.Get(b + p, 4);
        d.ents.push_back(x);
    }
    return true;
}

bool Process(const uint8_t* b, size_t n, Bytes& out, Stats& st) {
    if (n >= 4 && !memcmp(b, "DCX\0", 4)) {
        Bytes inner, changed;
        size_t start = 0, dcs = 0;
        if (!Undcx(b, n, inner, start, dcs, st)) return false;
        if (!Process(inner.data(), inner.size(), changed, st)) return false;
        out = DcxWrap(changed, b, start, dcs);
        return true;
    }
    if (n >= 4 && !memcmp(b, "BND4", 4)) {
        Bnd d;
        if (!ParseBnd(b, n, d)) { st.Skip("bad bnd4"); return false; }
        std::vector<Bytes> fresh(d.ents.size());
        std::vector<bool> has(d.ents.size(), false);
        bool any = false;
        for (size_t k = 0; k < d.ents.size(); ++k) {
            const auto& x = d.ents[k];
            if (x.off + x.comp > n) { st.Skip("bad bnd4"); return false; }
            if (Process(b + x.off, size_t(x.comp), fresh[k], st)) { has[k] = true; any = true; }
        }
        if (!any) return false;
        uint64_t first = n;
        for (const auto& x : d.ents) first = std::min(first, x.off);
        out.assign(b, b + first);
        for (size_t k = 0; k < d.ents.size(); ++k) {
            const auto& x = d.ents[k];
            const uint8_t* data = has[k] ? fresh[k].data() : b + x.off;
            const size_t len = has[k] ? fresh[k].size() : size_t(x.comp);
            while (out.size() % 16) out.push_back(0);
            d.e.Put(&out[x.compAt], 8, len);
            if (x.uncAt != SIZE_MAX) d.e.Put(&out[x.uncAt], 8, len);
            d.e.Put(&out[x.offAt], d.longOff ? 8 : 4, out.size());
            out.insert(out.end(), data, data + len);
        }
        return true;
    }
    if (n >= 4 && !memcmp(b, "TPF\0", 4)) return ShrinkTpf(b, n, out, st);
    return false;
}

struct File {
    HANDLE h = INVALID_HANDLE_VALUE;
    uint64_t size = 0;
    File(const std::wstring& path, bool write) {
        h = CreateFile2FromAppW(path.c_str(), write ? GENERIC_WRITE : GENERIC_READ, write ? 0 : FILE_SHARE_READ,
                                write ? CREATE_ALWAYS : OPEN_EXISTING, nullptr);
        if (h == INVALID_HANDLE_VALUE) fail("can't open " + Narrow(path) + " (error " + std::to_string(GetLastError()) + ")");
        LARGE_INTEGER s{};
        if (!write && GetFileSizeEx(h, &s)) size = (uint64_t)s.QuadPart;
    }
    ~File() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    File(const File&) = delete;
    void ReadAt(uint64_t at, uint8_t* p, size_t n) {
        LARGE_INTEGER pos; pos.QuadPart = (LONGLONG)at;
        if (!SetFilePointerEx(h, pos, nullptr, FILE_BEGIN)) fail("seek failed");
        while (n) {
            DWORD got = 0;
            const DWORD want = (DWORD)std::min<size_t>(n, 64u << 20);
            if (!ReadFile(h, p, want, &got, nullptr) || !got) fail("read failed");
            p += got; n -= got;
        }
    }
    void Write(const uint8_t* p, size_t n) {
        while (n) {
            DWORD wrote = 0;
            const DWORD want = (DWORD)std::min<size_t>(n, 64u << 20);
            if (!WriteFile(h, p, want, &wrote, nullptr) || wrote != want) fail("write failed (drive full?)");
            p += wrote; n -= wrote;
        }
    }
};

Bytes ReadAll(const std::wstring& path) {
    File f(path, false);
    Bytes b(size_t(f.size));
    if (!b.empty()) f.ReadAt(0, b.data(), b.size());
    return b;
}

void WriteAll(const std::wstring& path, const Bytes& b) {
    File f(path, true);
    f.Write(b.data(), b.size());
}

bool IsFolder(const std::wstring& p) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    return GetFileAttributesExFromAppW(p.c_str(), GetFileExInfoStandard, &a) && (a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
}
bool Exists(const std::wstring& p) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    return GetFileAttributesExFromAppW(p.c_str(), GetFileExInfoStandard, &a) != 0;
}

void MakeDirs(const std::wstring& path) {
    for (size_t i = 3; i <= path.size(); ++i)
        if (i == path.size() || path[i] == L'\\') CreateDirectoryFromAppW(path.substr(0, i).c_str(), nullptr);
}

void RemoveTree(const std::wstring& path) {
    WIN32_FIND_DATAW fd{};
    HANDLE f = FindFirstFileExFromAppW((path + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            const std::wstring child = path + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) RemoveTree(child);
            else DeleteFileFromAppW(child.c_str());
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    RemoveDirectoryFromAppW(path.c_str());
}

bool EndsWith(const std::wstring& s, const wchar_t* t) {
    const size_t n = wcslen(t);
    return s.size() >= n && !_wcsicmp(s.c_str() + s.size() - n, t);
}

struct Job { std::wstring rel; uint64_t bytes; bool split; };

void Walk(const std::wstring& root, const std::wstring& rel, std::vector<Job>& jobs) {
    WIN32_FIND_DATAW fd{};
    HANDLE f = FindFirstFileExFromAppW((root + L"\\" + rel + L"\\*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);
    if (f == INVALID_HANDLE_VALUE) return;
    std::vector<std::wstring> dirs;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        const std::wstring child = rel + L"\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { dirs.push_back(child); continue; }
        const uint64_t size = (uint64_t(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        if (EndsWith(child, L".tpfbhd")) {
            WIN32_FILE_ATTRIBUTE_DATA a{};
            const std::wstring bdt = root + L"\\" + child.substr(0, child.size() - 3) + L"bdt";
            if (GetFileAttributesExFromAppW(bdt.c_str(), GetFileExInfoStandard, &a))
                jobs.push_back({child, size + ((uint64_t(a.nFileSizeHigh) << 32) | a.nFileSizeLow), true});
        } else if (EndsWith(child, L".dcx") || EndsWith(child, L".tpf")) {
            jobs.push_back({child, size, false});
        }
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    for (const auto& d : dirs) Walk(root, d, jobs);
}

// One file (or a .tpfbhd + .tpfbdt pair): true when written.
bool RunJob(const std::wstring& src, const std::wstring& dst, const Job& job, Stats& st) {
    const std::wstring in = src + L"\\" + job.rel, out = dst + L"\\" + job.rel;
    const std::wstring dir = out.substr(0, out.find_last_of(L'\\'));
    if (!job.split) {
        const Bytes blob = ReadAll(in);
        Bytes res;
        if (!Process(blob.data(), blob.size(), res, st)) return false;
        MakeDirs(dir);
        WriteAll(out, res);
        return true;
    }
    // process_split, streamed: the .tpfbdt is read one entry at a time (one map file is 1.17 GB).
    Bytes head = ReadAll(in);
    if (head.size() < 4 || memcmp(head.data(), "BHF4", 4)) { st.Skip("bad bhf4"); return false; }
    Bnd d;
    if (!ParseBnd(head.data(), head.size(), d)) { st.Skip("bad bhf4"); return false; }
    const std::wstring inBdt = in.substr(0, in.size() - 3) + L"bdt", outBdt = out.substr(0, out.size() - 3) + L"bdt";
    File bdt(inBdt, false);
    uint64_t first = bdt.size;
    for (const auto& x : d.ents) first = std::min(first, x.off);
    for (const auto& x : d.ents) if (x.off + x.comp > bdt.size) { st.Skip("bad bhf4"); return false; }
    MakeDirs(dir);
    bool changed = false;
    {
        File o(outBdt, true);
        Bytes buf((size_t)first);
        if (!buf.empty()) bdt.ReadAt(0, buf.data(), buf.size());
        o.Write(buf.data(), buf.size());
        uint64_t pos = first;
        static const uint8_t zeros[16] = {};
        for (const auto& x : d.ents) {
            buf.resize(size_t(x.comp));
            if (!buf.empty()) bdt.ReadAt(x.off, buf.data(), buf.size());
            Bytes fresh;
            const bool now = Process(buf.data(), buf.size(), fresh, st);
            changed |= now;
            const Bytes& data = now ? fresh : buf;
            if (pos % 16) { o.Write(zeros, size_t(16 - pos % 16)); pos += 16 - pos % 16; }
            d.e.Put(&head[x.compAt], 8, data.size());
            if (x.uncAt != SIZE_MAX) d.e.Put(&head[x.uncAt], 8, data.size());
            d.e.Put(&head[x.offAt], d.longOff ? 8 : 4, pos);
            o.Write(data.data(), data.size());
            pos += data.size();
        }
    }
    if (!changed) { DeleteFileFromAppW(outBdt.c_str()); return false; }
    WriteAll(out, head);
    return true;
}

void WriteMark(const std::wstring& path, const std::string& text) {
    HANDLE h = CreateFile2FromAppW(path.c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD wrote = 0;
    WriteFile(h, text.data(), (DWORD)text.size(), &wrote, nullptr);
    CloseHandle(h);
}

}  // namespace

int BloodborneLiteFolder(const std::wstring& srcRoot, const std::wstring& dstRoot, std::string& detail,
                         const std::function<void(int)>& progress, unsigned threads) {
    const auto began = GetTickCount64();
    std::vector<Job> jobs;
    for (const wchar_t* folder : kFolders) {
        std::vector<Job> part;
        if (IsFolder(srcRoot + L"\\" + folder)) Walk(srcRoot, folder, part);
        jobs.insert(jobs.end(), part.begin(), part.end());
    }
    if (jobs.empty()) { detail += "bloodborne lite: no chr/parts/obj/map files in " + Narrow(srcRoot) + "\n"; return -1; }
    // Biggest first, so the last thread doesn't finish alone on a 1 GB map file.
    std::stable_sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return a.bytes > b.bytes; });
    uint64_t total = 0;
    for (const auto& j : jobs) total += j.bytes;
    if (!threads) threads = std::max(1u, std::min(4u, std::thread::hardware_concurrency()));
    std::atomic<size_t> next{0};
    std::atomic<uint64_t> doneBytes{0};
    std::atomic<int> written{0};
    std::atomic<bool> failed{false};
    std::mutex lock;
    Stats all;
    std::string error;
    int lastReported = -1;
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < threads; ++t) {
        pool.emplace_back([&] {
            Stats st;
            for (size_t i; !failed && (i = next++) < jobs.size();) {
                try {
                    if (RunJob(srcRoot, dstRoot, jobs[i], st)) ++written;
                } catch (const std::exception& e) {
                    std::lock_guard<std::mutex> g(lock);
                    if (!failed.exchange(true)) error = Narrow(jobs[i].rel) + ": " + e.what();
                }
                const int permille = int((doneBytes += jobs[i].bytes) * 1000 / std::max<uint64_t>(1, total));
                if (progress) {
                    std::lock_guard<std::mutex> g(lock);
                    if (permille / 10 != lastReported / 10) { lastReported = permille; progress(permille); }
                }
            }
            std::lock_guard<std::mutex> g(lock);
            all.Add(st);
        });
    }
    for (auto& t : pool) t.join();
    const double s = (GetTickCount64() - began) / 1000.0;
    char line[512];
    snprintf(line, sizeof(line), "bloodborne lite: %d files written of %zu read (%.0f MiB) in %.0f s, %u threads; textures %llu, shrunk %llu; texture bytes %.0f -> %.0f MiB; kept:",
             written.load(), jobs.size(), total / 1048576.0, s, threads, (unsigned long long)all.textures,
             (unsigned long long)all.shrunk, all.before / 1048576.0, all.after / 1048576.0);
    detail += line;
    for (const auto& [k, v] : all.skipped) detail += " " + k + "=" + std::to_string(v);
    detail += "\n";
    if (failed) { detail += "bloodborne lite: failed: " + error + "\n"; return -1; }
    return written;
}

int BloodborneMakeLitePack(const std::wstring& gameFolder, std::string& detail, const std::function<void(int)>& progress,
                           unsigned threads) {
    const std::wstring src = gameFolder + L"\\GameData109\\dvdroot_ps4", lite = gameFolder + L"\\GameData109-lite",
                       part = lite + L".xstation-part", mark = gameFolder + L"\\xstation-bloodborne-lite.txt";
    if (IsFolder(lite)) { WriteMark(mark, "found"); detail += "bloodborne lite: already there\n"; return 0; }
    RemoveTree(part);
    MakeDirs(part + L"\\dvdroot_ps4");
    const int n = BloodborneLiteFolder(src, part + L"\\dvdroot_ps4", detail, progress, threads);
    if (n < 0) {
        RemoveTree(part);
        WriteMark(mark, "tried");
        return -1;
    }
    if (!MoveFileFromAppW(part.c_str(), lite.c_str())) {
        detail += "bloodborne lite: rename failed (error " + std::to_string(GetLastError()) + ")\n";
        RemoveTree(part);
        WriteMark(mark, "tried");
        return -1;
    }
    WriteMark(mark, "made " + std::to_string(n));
    return n;
}

bool BloodborneLiteNeeded(const std::wstring& gameFolder) {
    const std::wstring mark = gameFolder + L"\\xstation-bloodborne-lite.txt";
    if (Exists(mark)) return false;
    if (IsFolder(gameFolder + L"\\GameData109-lite")) { WriteMark(mark, "found"); return false; }
    return IsFolder(gameFolder + L"\\GameData109\\dvdroot_ps4\\chr");
}
