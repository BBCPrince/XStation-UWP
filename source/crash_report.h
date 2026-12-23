#pragma once
// An unfinished session only tells us where to look for a fault. Offer a report
// for a recorded exception or an explicit runtime failure. Sending is opt-in.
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
inline std::string buildVersion;
inline unsigned long long sessionFileTime = 0;
inline bool ended = false;            // closed on purpose, out of memory, or stopped by itself: later states don't replace it
inline LPTOP_LEVEL_EXCEPTION_FILTER earlier = nullptr;

inline long long BootTime() { return static_cast<long long>(_time64(nullptr)) - static_cast<long long>(GetTickCount64() / 1000); }

inline void State(const char* state, long long a = 0, long long b = 0) {
    if (folder.empty()) return;
    std::ofstream f(folder + L"\\session.txt", std::ios::trunc);
    f << state << ' ' << BootTime() << ' ' << a << ' ' << b << ' ' << since
      << ' ' << buildVersion << ' ' << sessionFileTime << '\n';
}
inline void Begin(const std::wstring& title, const std::string& version) {
    folder = title;
    since = static_cast<long long>(_time64(nullptr));
    buildVersion = version;
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    sessionFileTime = (static_cast<unsigned long long>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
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
    bool UnconfirmedExit() const { return code=="Closed without a crash record" ||
        code=="Stopped by itself (result 0, error 0)"; }
    bool Valid() const { return !game.empty() && !code.empty() && !UnconfirmedExit(); }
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
inline std::vector<std::string> Tail(const std::wstring& path, long long bytes, long long since,
                                     unsigned long long startTime = 0, bool head = false) {
    std::vector<std::string> rows;
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info)) return rows;
    const long long written = static_cast<long long>(((static_cast<unsigned long long>(info.ftLastWriteTime.dwHighDateTime) << 32 | info.ftLastWriteTime.dwLowDateTime) / 10000000ull) - 11644473600ull);
    const auto stamp = (static_cast<unsigned long long>(info.ftLastWriteTime.dwHighDateTime) << 32) |
                       info.ftLastWriteTime.dwLowDateTime;
    if (startTime ? stamp < startTime : written + 2 < since) return rows;
    std::ifstream f(path, std::ios::binary);
    if (!f) return rows;
    f.seekg(0, std::ios::end);
    const long long size = static_cast<long long>(f.tellg());
    if (size <= 0) return rows;
    f.seekg(!head && size > bytes ? size - bytes : 0);
    std::string data(static_cast<size_t>((std::min)(size,bytes)), '\0');
    f.read(data.data(),static_cast<std::streamsize>(data.size()));
    data.resize(static_cast<size_t>(f.gcount()));
    size_t pos = 0;
    while (pos < data.size()) {
        const auto end = data.find('\n',pos);
        if (end == std::string::npos && head && size > bytes) break;
        if (pos || head || size <= bytes) {
            auto row = data.substr(pos,end-pos);
            if (!row.empty() && row.back() == '\r') row.pop_back();
            if (row.size() <= 4096) rows.push_back(std::move(row));
        }
        if (end == std::string::npos) break;
        pos = end+1;
    }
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

// Only formatted codes, known module offsets and selected counters leave the
// device. Never include raw register dumps, stack contents or log strings.
using Tick = unsigned long long;
inline std::string Hex(Tick v) {
    char text[20]{};
    std::snprintf(text,sizeof text,"0x%llX",v);
    return text;
}
inline std::string Site(const std::string& in) {
    Tick rva = 0;
    if (sscanf_s(in.c_str(),"guest offset 0x%llx",&rva)==1 && rva<0x20000000)
        return "guest+"+Hex(rva);
    const auto plus = in.find("+0x");
    if (plus==std::string::npos || sscanf_s(in.c_str()+plus+3,"%llx",&rva)!=1 || rva>0xffffffffull)
        return {};
    for (const char* name : {"bb-uwp-runtime.dll","vulkan_dzn.dll","vulkan-1.dll","XStation.exe",
                             "ucrtbase.dll","ntdll.dll","kernelbase.dll","d3d12.dll","d3d12core.dll",
                             "dxgi.dll","kernel32.dll","libc++.dll","vcruntime140.dll","msvcp140.dll"})
        if (!_stricmp(in.substr(0,plus).c_str(),name)) return std::string(name)+"+"+Hex(rva);
    return "other+"+Hex(rva);
}
inline std::string CompactSite(const std::string& site) {
    const auto plus=site.find('+');
    if (plus==std::string::npos) return {};
    const auto name=site.substr(0,plus);
    return (name=="bb-uwp-runtime.dll" ? "BB" : name=="vulkan_dzn.dll" ? "DZN" :
            name.substr(0,name.find('.'))) + site.substr(plus);
}
inline std::string Reason(const std::string& row) {
    for (const char* token : {"VK_ERROR_DEVICE_LOST","DXGI_ERROR_DEVICE_REMOVED","DXGI_ERROR_DEVICE_HUNG",
                              "VK_ERROR_OUT_OF_DEVICE_MEMORY","VK_ERROR_OUT_OF_HOST_MEMORY",
                              "E_OUTOFMEMORY","bad_alloc","VK_ERROR_INITIALIZATION_FAILED",
                              "VK_ERROR_OUT_OF_POOL_MEMORY","VK_ERROR_FRAGMENTED_POOL",
                              "VK_ERROR_INVALID_SHADER_NV","VK_ERROR_MEMORY_MAP_FAILED",
                              "VK_ERROR_UNKNOWN","ERROR_DISK_FULL","ERROR_NO_SYSTEM_RESOURCES"})
        if (row.find(token)!=std::string::npos) return token;
    if (row.find("Invalid shader address")!=std::string::npos) return "invalid shader address";
    if (row.find("Assertion failed")!=std::string::npos) return "assertion failed";
    if (Has(row,{"out_of_device_memory","out_of_host_memory","e_outofmemory","8007000e","bad_alloc"}))
        return "E_OUTOFMEMORY";
    if (row.find("error=1450")!=std::string::npos) return "system resources (1450)";
    if (row.find("error=1455")!=std::string::npos) return "commit limit (1455)";
    return {};
}
struct Evidence {
    unsigned long code=0;
    unsigned op=99,low=65536,warm=0,guard=0,cached=0,direct=0;
    Tick tick=0,load=0,missTick=0;
    unsigned sampledCached=0,sampledDirect=0;
    bool loading=false;
    std::string site,guest,frames,reason,budget,pager;
    unsigned frameCount=0;

    void Observe(const std::string& row) {
        if (row.rfind("XsFatal1 ",0)==0) {
            const auto end=row.find(" at=");
            unsigned long c=0;
            if (sscanf_s(row.c_str(),"XsFatal1 code=%8lx op=%u low=%u tick=%llu warm=%u guard=%u cached=%u direct=%u",
                         &c,&op,&low,&tick,&warm,&guard,&cached,&direct)==8 && end!=std::string::npos) {
                code=c;
                site=Site(row.substr(end+4));
            }
            return;
        }
        if (row.rfind("Fault: ",0)==0 && !code) {
            const auto at=row.find(" at ");
            if (at==std::string::npos) return;
            site=Site(row.substr(at+4));
            Tick addr=0;
            for (const char* action : {"read","write","execute"}) {
                const auto prefix=std::string("Fault: ")+action+" access to ";
                if (row.rfind(prefix,0)==0 && sscanf_s(row.c_str()+prefix.size(),"%llx",&addr)==1) {
                    code=EXCEPTION_ACCESS_VIOLATION;
                    op=action[0]=='r'?0:action[0]=='w'?1:8;
                    if (addr<65536) low=static_cast<unsigned>(addr);
                }
            }
            if (!code) sscanf_s(row.c_str(),"Fault: exception 0x%8lx",&code);
            return;
        }
        Tick offset=0;
        if (sscanf_s(row.c_str(),"XsGuest1 offset=%llx",&offset)==1 && offset<0x20000000)
            guest=Hex(offset);
        if (row.rfind("  native unwind #",0)==0 || row.rfind("  #",0)==0) {
            const auto pos=row.find(' ',row.find('#'));
            if (pos==std::string::npos) return;
            const auto loc=Site(row.substr(pos+1));
            if (loc.rfind("guest+",0)==0) {
                if (guest.empty()) guest=loc.substr(6);
            } else if (!loc.empty() && frameCount<5 && row.rfind("  native",0)==0 && loc!=site) {
                frames+=(frames.empty()?"":" ")+CompactSite(loc);
                ++frameCount;
            }
            return;
        }
        if (code) return;
        if (sscanf_s(row.c_str(),"XsPixel1 tick=%llu cached=%u direct=%u",&missTick,&sampledCached,&sampledDirect)==3)
            return;
        if (row.rfind("Port fix load_speed: loading screen ",0)==0) {
            Tick when=0;
            if (sscanf_s(row.c_str(),"Port fix load_speed: loading screen up at %llu",&when)==1) {
                load=when; loading=true;
            } else if (sscanf_s(row.c_str(),"Port fix load_speed: loading screen gone at %llu",&when)==1) {
                load=when; loading=false;
            }
        }
        unsigned room=0,minRoom=0,failed=0,diffs=0;
        Tick when=0;
        if (sscanf_s(row.c_str(),"XsBudget506 tick=%llu room=%u low=%u",&when,&room,&minRoom)==3)
            budget="room "+std::to_string(room)+" MiB";
        if (row.rfind("Pager trace ",0)==0) {
            const auto f=row.find(", failed "),d=row.find(", fill diffs ");
            if (f!=std::string::npos && d!=std::string::npos &&
                sscanf_s(row.c_str()+f,", failed %u",&failed)==1 &&
                sscanf_s(row.c_str()+d,", fill diffs %u",&diffs)==1)
                pager="pager failures "+std::to_string(failed)+", differences "+std::to_string(diffs);
        }
        if (row.size()<1024) {
            auto why=Reason(row);
            if (!why.empty()) reason=why;
        }
    }
};

// Read settings from the run that failed, even after an update or a settings change.
inline std::string RenderMode(const std::vector<std::string>& rows) {
    std::string mode,scene,cache,target;
    for (const auto& row : rows) {
        unsigned w=0,h=0,native=0,reuse=0;
        unsigned fps=0;
        if (sscanf_s(row.c_str(),"XsMode1 target=%u",&fps)==1 && (fps==30 || fps==60))
            target=std::to_string(fps)+" FPS target";
        if (sscanf_s(row.c_str(),"XsScene467 render=%ux%u",&w,&h)==2 && w<=8192 && h<=8192)
            scene=std::to_string(w)+"x"+std::to_string(h);
        if (sscanf_s(row.c_str(),"XsSlots468 native60=%u",&native)==1)
            mode=native?"native 60":"native 60 off";
        if (sscanf_s(row.c_str(),"XsDraw485 active=%u native60=%u",&reuse,&native)==2) {
            mode=native?"native 60":"native 60 off";
            cache=reuse?"draw reuse on":"draw reuse off";
        }
    }
    if (!target.empty()) mode=target;
    return scene+(mode.empty()?"":" "+mode)+(cache.empty()?"":" "+cache);
}

// Consume the marker once. Only read a bounded part of each current-session log.
inline Kind Read(const std::wstring& title, const std::string& game, const std::string& version, Report& out) {
    out={};
    std::string state,recordedVersion;
    long long boot=0,a=0,b=0,start=0;
    Tick stamp=0;
    {
        std::ifstream f(title+L"\\session.txt");
        f>>state>>boot>>a>>b>>start>>recordedVersion>>stamp;
    }
    DeleteFileW((title+L"\\session.txt").c_str());
    if (state!="running" && state!="stopped") return Kind::None;
    auto read=[&](const wchar_t* name,long long bytes,bool head=false) {
        return Tail(title+L"\\"+name,bytes,start,stamp,head);
    };
    Evidence e;
    for (const auto& row:read(L"runtime-stderr.log",128*1024)) e.Observe(row);
    unsigned long number=0;
    std::string where;
    for (const auto& r:read(L"crash-record.txt",1024)) {
        const auto space=r.find(' ');
        if (space==8 && sscanf_s(r.c_str(),"%8lx",&number)==1) where=Site(r.substr(space+1));
    }
    if (!number) { number=e.code; where=e.site; }
    if (!number && std::llabs(boot-BootTime())>120) return Kind::None;
    if (number==0xC0000017 || number==0xC000012D) return Kind::Memory;
    if (!number && Has(e.reason,{"out_of_device_memory","out_of_host_memory","e_outofmemory","bad_alloc"}))
        return Kind::Memory;

    // A forced close can leave "running" behind. Warnings, partial stacks and
    // first-chance exceptions can all occur in a healthy game.
    if (!number && !(state=="stopped" && (a!=0 || b!=0))) return Kind::None;

    out.game=Clean(game);
    out.version=std::regex_match(recordedVersion,std::regex(R"(\d{1,5}(\.\d{1,5}){3})"))?recordedVersion:version;
    if (number) {
        out.code=Hex(number);
        if (*Meaning(number)) out.code+=std::string(" ")+Meaning(number);
        if (!where.empty()) out.code+=" in "+where;
    } else {
        out.code="Stopped by itself (result "+std::to_string(a)+", error "+std::to_string(b)+")";
    }

    out.memory="unknown";
    Tick newest=0,used=0,limit=0,peak=0;
    for (const auto& r:read(L"app-memory.csv",8192)) {
        Tick t=0,u=0,l=0;
        if (std::count(r.begin(),r.end(),',')>=13 && sscanf_s(r.c_str(),"%llu,%llu,%llu,",&t,&u,&l)==3 &&
            l && (!e.tick || t<=e.tick)) {
            newest=t; used=u; limit=l; peak=(std::max)(peak,u);
        }
    }
    if (limit) {
        out.memory=std::to_string(used>>20)+" of "+std::to_string(limit>>20)+" MiB";
        if ((peak>>20)>(used>>20)) out.memory+=", recent peak "+std::to_string(peak>>20);
        if (e.tick>=newest && newest) out.memory+=", "+std::to_string(e.tick-newest)+" ms before";
    }
    auto add=[&](const std::string& line) {
        if (!line.empty() && out.log.size()+line.size()<850) out.log+=line+"\n";
    };
    if (e.code==number && number==EXCEPTION_ACCESS_VIOLATION && e.op!=99) {
        std::string access=e.op==0?"Read":e.op==1?"Write":e.op==8?"Execute":"Access";
        add(access+(e.low<65536?" at "+Hex(e.low):" outside low 64 KiB")+
            (e.guest.empty()?"":" | guest caller "+e.guest));
    } else if (!e.guest.empty()) add("Guest caller "+e.guest);
    if (!e.frames.empty()) add("Stack "+e.frames);
    if (!number && e.frames.empty()) {
        // First-chance exceptions can be handled. Never label one as the cause.
        const auto trace=read(L"native-crash194.log",16384);
        for (auto it=trace.rbegin();it!=trace.rend();++it) {
            unsigned long seen=0;
            if (sscanf_s(it->c_str(),"exception=%8lx",&seen)!=1 || !*Meaning(seen) || seen==0xE06D7363) continue;
            const auto m=it->find("; module="),r=it->find("; rva=");
            std::string site;
            if (m!=std::string::npos && r!=std::string::npos && r>=m+9) {
                auto mod=it->substr(m+9,r-m-9);
                site=Site(mod.substr(mod.find_last_of("\\/")+1)+"+0x"+it->substr(r+6));
            }
            add("Possibly handled "+Hex(seen)+(site.empty()?"":" in "+site));
            break;
        }
    }
    add(RenderMode(read(L"runtime-stdout.log",128*1024,true)));
    if (e.tick) {
        std::string activity=e.warm?"Shader warm-up active":"Shader warm-up inactive";
        if (e.load && e.tick>=e.load)
            activity+=" | "+std::to_string(e.tick-e.load)+" ms since loading "+(e.loading?"started":"ended");
        add(activity);
        if (e.guard) {
            std::string misses="Missing pixel data: cached "+std::to_string(e.cached)+", direct "+std::to_string(e.direct);
            if (e.cached || e.direct) {
                if (e.missTick && e.tick>=e.missTick && e.cached==e.sampledCached && e.direct==e.sampledDirect)
                    misses+=" | last change sampled "+std::to_string(e.tick-e.missTick)+" ms before";
                else misses+=" | no matching sample";
            }
            add(misses);
        } else add("Pixel shader guard unavailable");
    }
    if (!e.budget.empty() || !e.pager.empty())
        add("Last sample "+e.budget+(!e.budget.empty()&&!e.pager.empty()?" | ":"")+e.pager);
    if (!e.reason.empty()) add("Earlier log event: "+e.reason);
    if (out.log.empty()) out.log="No diagnostic details recorded\n";
    return Kind::Crash;
}

// A report that couldn't be sent waits here for the next launch.
inline void Keep(const std::wstring& file, const Report& r) {
    if (!r.Valid()) return;
    std::ofstream f(file, std::ios::trunc);
    f << r.game << '\n' << r.version << '\n' << r.code << '\n' << r.memory << '\n' << r.log;
}
inline Report Kept(const std::wstring& file) {
    Report r;
    std::ifstream f(file);
    std::getline(f, r.game); std::getline(f, r.version); std::getline(f, r.code); std::getline(f, r.memory);
    // A previous release could queue a marker-only report for a later retry.
    if (r.UnconfirmedExit()) {
        f.close();
        DeleteFileW(file.c_str());
        return {};
    }
    for (std::string line; std::getline(f, line);) r.log += line + "\n";
    return r;
}

} // namespace CrashReport
