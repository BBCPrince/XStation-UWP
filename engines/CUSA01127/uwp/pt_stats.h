// SPDX-License-Identifier: GPL-3.0-or-later
// Hallway Engine by LoreanXavier, modified for XStation UWP.
#include <winrt/Windows.System.h>
#include <atomic>
#include <thread>
#include <condition_variable>
#include <chrono>
#include <mutex>
#include <ctime>

namespace {
std::atomic<uint64_t> xsPresents{}, xsMiB{};
std::atomic<int> xsFps{-1};

class XStationStats {
    std::mutex mutex;
    std::condition_variable changed;
    bool done=false;
    std::thread worker;
    void collect() {
        using namespace Windows::System;
        init_apartment(apartment_type::multi_threaded);
        std::ofstream out(local/"app-memory.csv",std::ios::trunc);
        out<<"tick_ms,app_usage_bytes,app_limit_bytes,phase,private_commit_bytes,shared_commit_bytes,peak_private_commit_bytes,presentation_fps,presentation_fps_valid,unique_game_fps,unique_game_fps_valid,unique_frames_total,unique_sample_tick_ms,reused_presents_total,peak_sampled_app_usage_bytes\n";
        const auto start=GetTickCount64();
        uint64_t previous=0, peak=0, prior=0, lastStat=0, stamp=start;
        std::ifstream(local/"stats.txt")>>prior;
        double fps=0;
        bool valid=false;
        for(;;){
            const auto now=GetTickCount64();
            const auto frames=xsPresents.load(std::memory_order_relaxed);
            const bool tick=now-stamp>=1000;
            if(tick){
                fps=double(frames-previous)*1000.0/double(now-stamp);
                valid=previous!=0;
                if(valid)xsFps.store(int(fps+0.5),std::memory_order_relaxed);
                stamp=now;
                previous=frames;
            }
            const auto used=MemoryManager::AppMemoryUsage();
            const auto limit=MemoryManager::AppMemoryUsageLimit();
            const auto report=MemoryManager::GetAppMemoryReport();
            const auto priv=report.PrivateCommitUsage(),total=report.TotalCommitUsage();
            if(used>peak)peak=used;
            xsMiB.store(used>>20,std::memory_order_relaxed);
            out<<now<<','<<used<<','<<limit<<','<<(frames?2:1)<<','<<priv<<','<<(total>=priv?total-priv:0)<<','<<report.PeakPrivateCommitUsage()<<','<<fps<<','<<int(valid)<<",0,0,0,0,0,"<<peak<<'\n';
            if(tick)out.flush();
            if(!lastStat || now-lastStat>=10000){
                std::ofstream(local/"stats.txt",std::ios::trunc)<<prior+(now-start)/1000<<' '<<std::time(nullptr)<<'\n';
                lastStat=now;
            }
            std::unique_lock lock(mutex);
            if(changed.wait_for(lock,std::chrono::milliseconds(250),[this]{return done;}))break;
        }
        std::ofstream(local/"stats.txt",std::ios::trunc)<<prior+(GetTickCount64()-start)/1000<<' '<<std::time(nullptr)<<'\n';
        note("Peak sampled UWP usage MiB "+std::to_string(peak>>20));
    }
public:
    XStationStats():worker([this]{try{collect();}catch(...){note("Memory monitor unavailable");}}){}
    ~XStationStats(){
        {std::lock_guard lock(mutex);done=true;}
        changed.notify_all();
        worker.join();
    }
};
}
extern "C" void xs_present() noexcept {xsPresents.fetch_add(1,std::memory_order_relaxed);}
extern "C" uint64_t xs_memory_mib() noexcept {return xsMiB.load(std::memory_order_relaxed);}
extern "C" int xs_fps() noexcept {return xsFps.load(std::memory_order_relaxed);}
