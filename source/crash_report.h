#pragma once
// XStation (2026-12-22): tells at the next launch that a game crashed, and makes the short report the user may send.
// The game keeps Titles\<id>\session.txt up to date while it runs. Only a session that was still "running", in front, on the
// same console start counts as a crash (after a restart only with a crash record). Nothing is sent from here.
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <regex>
#include <string>
#include <vector>

namespace CrashReport {

// ---- in the game ----
inline std::wstring folder;           // Titles\<id>
inline HANDLE record = INVALID_HANDLE_VALUE;
inline LONG recorded = 0;
inline long long since = 0;             // when this session started (Unix time)
inline bool ended = false;            // closed on purpose, out of memory, or stopped by itself: later states don't replace it
inline LPTOP_LEVEL_EXCEPTION_FILTER earlier = nullptr;

inline long long BootTime() { return static_cast<long long>(_time64(nullptr)) - static_cast<long long>(GetTickCount64() / 1000); }

inline void State(const char* state, long long a = 0, long long b = 0) {
    if (folder.empty()) return;
    std::ofstream f(folder + L"\\session.txt", std::ios::trunc);
    f << state << ' ' << BootTime() << ' ' << a << ' ' << b << ' ' << since << '\n';
}
inline void Begin(const std::wstring& title) {
    folder = title;
    since = static_cast<long long>(_time64(nullptr));
    record = CreateFile2((folder + L"\\crash-record.txt").c_str(), GENERIC_WRITE, FILE_SHARE_READ, CREATE_ALWAYS, nullptr);
    State("running");
}
inline void Front(bool front) { if (!ended) State(front ? "running" : "background"); }
inline void End(const char* state, long long a = 0, long long b = 0) { if (!ended) { ended = true; State(state, a, b); } }

inline void Record(EXCEPTION_POINTERS* ep) { // the process is ending: no heap, one write
    if (record == INVALID_HANDLE_VALUE || InterlockedIncrement(&recorded) != 1) return;
    const auto* e = ep->ExceptionRecord;
    HMODULE module{};
    char path[512]{}, line[700]{};
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<const char*>(e->ExceptionAddress), &module);
    if (module) GetModuleFileNameA(module, path, sizeof(path) - 1);
    const char* name = path;
    for (const char* p = path; *p; ++p) if (*p == '\\') name = p + 1;
    const int n = snprintf(line, sizeof(line), "%08lX %s+0x%llX\n", static_cast<unsigned long>(e->ExceptionCode), *name ? name : "unknown",
                           static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(e->ExceptionAddress) - reinterpret_cast<uintptr_t>(module)));
    DWORD written{};
    if (n > 0) { WriteFile(record, line, static_cast<DWORD>(n), &written, nullptr); FlushFileBuffers(record); }
}
inline LONG WINAPI Unhandled(EXCEPTION_POINTERS* ep) {
    Record(ep);
    return earlier ? earlier(ep) : EXCEPTION_CONTINUE_SEARCH;
}
inline void Watch() { earlier = SetUnhandledExceptionFilter(Unhandled); }

// ---- at the next launch ----
struct Report {
    std::string game, version, code, memory, log;
    bool Valid() const { return !game.empty() && !code.empty(); }
};
enum class Kind { None, Crash, Memory };

// No folders (they can hold a user or drive name), network addresses or email addresses.
inline std::string Clean(std::string s) {
    static const std::regex folders(R"(([A-Za-z]:|\\\\)[\\/]([^\\/:*?"<>|=;,\r\n]+[\\/])+)"), address(R"(\b\d{1,3}\.\d{1,3}\.\d{1,3}\.\d{1,3}\b)"),
        hardware(R"(\b([0-9A-Fa-f]{2}[:-]){5}[0-9A-Fa-f]{2}\b)"), email(R"([A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\.[A-Za-z]{2,})");
    s = std::regex_replace(s, folders, "");
    s = std::regex_replace(s, address, "[address]");
    s = std::regex_replace(s, hardware, "[address]");
    s = std::regex_replace(s, email, "[email]");
    std::string out;
    for (const unsigned char c : s) if (c >= 32 && c < 127) out += static_cast<char>(c);
    if (out.size() > 150) out = out.substr(0, 147) + "...";
    return out;
}
// The end of a log, if this session wrote it (a crash before the engine opened its log leaves the one from last time).
inline std::vector<std::string> Tail(const std::wstring& path, long long bytes, long long since) {
    std::vector<std::string> rows;
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info)) return rows;
    const long long written = static_cast<long long>(((static_cast<unsigned long long>(info.ftLastWriteTime.dwHighDateTime) << 32 | info.ftLastWriteTime.dwLowDateTime) / 10000000ull) - 11644473600ull);
    if (written + 2 < since) return rows;
    std::ifstream f(path, std::ios::binary);
    if (!f) return rows;
    f.seekg(0, std::ios::end);
    const long long size = static_cast<long long>(f.tellg());
    f.seekg(size > bytes ? size - bytes : 0);
    for (std::string row; std::getline(f, row);) rows.push_back(row);
    if (size > bytes && !rows.empty()) rows.erase(rows.begin()); // it starts part way through
    return rows;
}
inline bool Has(const std::string& s, std::initializer_list<const char*> words) {
    std::string low = s;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(tolower(c)); });
    for (const char* w : words) if (low.find(w) != std::string::npos) return true;
    return false;
}
inline const char* Meaning(unsigned long code) {
    switch (code) {
    case 0xC0000005: return "access violation";
    case 0xC000001D: return "illegal instruction";
    case 0xC0000094: return "divide by zero";
    case 0xC00000FD: return "stack overflow";
    case 0xC0000374: return "heap damaged";
    case 0xC0000409: case 0xC0000602: return "stopped itself";
    case 0xE06D7363: return "C++ error";
    case 0x80000003: return "breakpoint";
    default: return "";
    }
}

// Reads and removes the session: a crash is told once.
inline Kind Read(const std::wstring& title, const std::string& game, const std::string& version, Report& out) {
    std::string state;
    long long boot = 0, a = 0, b = 0, start = 0;
    { std::ifstream f(title + L"\\session.txt"); f >> state >> boot >> a >> b >> start; }
    DeleteFileW((title + L"\\session.txt").c_str());
    std::string code, where;
    { std::ifstream f(title + L"\\crash-record.txt"); f >> code; std::getline(f >> std::ws, where); }
    if (state != "running" && state != "stopped") return Kind::None;
    if (code.empty() && std::llabs(boot - BootTime()) > 120) return Kind::None; // the console was restarted or lost power
    const unsigned long number = code.empty() ? 0 : std::strtoul(code.c_str(), nullptr, 16);
    if (number == 0xC0000017 || number == 0xC000012D) return Kind::Memory;

    std::vector<std::string> errors, last;
    const auto rows = Tail(title + L"\\runtime-stderr.log", 48 * 1024, start);
    for (const auto& r : rows) {
        const bool counters = r.rfind("Xs", 0) == 0 || r.rfind("Pager", 0) == 0;
        if (r.size() < 4 || counters) continue;
        last.push_back(r);
        if (Has(r, {"error", "fail", "assert", "fatal", "abort", "device_hung", "device_removed", "device_lost", "device lost", "unhandled", "out_of_", "bad_alloc"})) errors.push_back(r);
    }
    for (size_t i = errors.size() > 12 ? errors.size() - 12 : 0; i < errors.size(); ++i)
        if (Has(errors[i], {"out_of_device_memory", "out_of_host_memory", "e_outofmemory", "8007000e", "bad_alloc"})) return Kind::Memory;

    out = {};
    out.game = Clean(game);
    out.version = version; // looks like a network address to Clean
    if (state == "stopped") out.code = "Stopped by itself (result " + std::to_string(a) + ", error " + std::to_string(b) + ")";
    else if (!code.empty()) out.code = "0x" + code + (*Meaning(number) ? std::string(" ") + Meaning(number) : "") + " in " + Clean(where);
    else out.code = "Closed without a crash record";
    out.memory = "unknown";
    { // tick_ms,app_usage_bytes,app_limit_bytes,...
        const auto csv = Tail(title + L"\\app-memory.csv", 8192, start);
        for (auto it = csv.rbegin(); it != csv.rend(); ++it) {
            unsigned long long tick = 0, used = 0, limit = 0;
            if (std::count(it->begin(), it->end(), ',') >= 13 && sscanf_s(it->c_str(), "%llu,%llu,%llu,", &tick, &used, &limit) == 3 && limit) {
                out.memory = std::to_string(used >> 20) + " of " + std::to_string(limit >> 20) + " MiB";
                break;
            }
        }
    }
    std::vector<std::string> pick;
    auto add = [&](const std::string& r) { const auto c = Clean(r); if (!c.empty() && std::find(pick.begin(), pick.end(), c) == pick.end()) pick.push_back(c); };
    if (code.empty()) { // the last serious exception anyone saw; it may have been handled
        const auto trace = Tail(title + L"\\native-crash194.log", 16 * 1024, start);
        for (auto it = trace.rbegin(); it != trace.rend(); ++it)
            if (Has(*it, {"exception=c0000005", "exception=c000001d", "exception=c0000094", "exception=c00000fd", "exception=c0000374", "exception=c0000409", "exception=c0000602"})) {
                std::string t = *it;
                if (const auto cut = t.find("; info="); cut != std::string::npos) t.resize(cut);
                add("Last seen: " + t);
                break;
            }
    }
    for (size_t i = errors.size() > 4 ? errors.size() - 4 : 0; i < errors.size(); ++i) add(errors[i]);
    for (size_t i = last.size() > 4 ? last.size() - 4 : 0; i < last.size(); ++i) add(last[i]);
    for (const auto& r : pick) out.log += r + "\n";
    if (out.log.empty()) out.log = "(nothing in the log)\n";
    return Kind::Crash;
}

// A report that couldn't be sent waits here for the next launch.
inline void Keep(const std::wstring& file, const Report& r) {
    std::ofstream f(file, std::ios::trunc);
    f << r.game << '\n' << r.version << '\n' << r.code << '\n' << r.memory << '\n' << r.log;
}
inline Report Kept(const std::wstring& file) {
    Report r;
    std::ifstream f(file);
    std::getline(f, r.game); std::getline(f, r.version); std::getline(f, r.code); std::getline(f, r.memory);
    for (std::string line; std::getline(f, line);) r.log += line + "\n";
    return r;
}

} // namespace CrashReport
