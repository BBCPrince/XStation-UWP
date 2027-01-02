// XStation (2026-12-29): the game's menu asks for the online part only when the player picks "Play online" (the engine's
// xs_coop_set_host). Then: the gamertag, the account on the co-op server, the event files and coop.txt. Nothing before that.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.System.Profile.h>
#include <winrt/Windows.UI.Core.h>
#include "coop_online.h"

namespace CoopHost {

inline std::wstring local, title, games; // LocalState, Titles\<id>, the game's folder
inline winrt::Windows::UI::Core::CoreDispatcher ui{nullptr};
inline void (*note)(const std::string&) = nullptr; // the log; never a name
inline std::atomic<int> state{-1};                 // -1 not asked yet, 0 working, 1 ready, 2 failed
inline std::mutex lock;
inline std::string words;                          // for the player when it failed

inline std::mutex files;                           // coop.txt: written for the game, and the sign-in taken out of it again
inline std::atomic<unsigned> turn{0};              // each Play online; an older one's clean-up does nothing
inline std::atomic<bool> handed{false};

struct Tag { std::mutex m; std::condition_variable cv; bool done = false; std::string name; };

// On the UI thread: the Xbox may ask the player for permission. Never DisplayName: that is the person's real name.
inline winrt::fire_and_forget ReadTag(std::shared_ptr<Tag> to) {
    using namespace winrt; using namespace std::chrono_literals;
    std::string name;
    try {
        if (Windows::System::Profile::AnalyticsInfo::VersionInfo().DeviceFamily() == L"Windows.Xbox") {
            const auto all = co_await Windows::System::User::FindAllAsync();
            for (const auto& user : all) {
                if (user.AuthenticationStatus() == Windows::System::UserAuthenticationStatus::Unauthenticated) continue;
                if (const auto value = co_await user.GetPropertyAsync(L"Gamertag")) name = to_string(unbox_value_or<hstring>(value, L""));
                if (!name.empty()) break;
            }
        }
    } catch (...) {}
    std::scoped_lock hold{to->m};
    to->name = name; to->done = true; to->cv.notify_all();
}

inline void Work() {
    std::wstring error;
    bool ok = false;
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        std::wstring data = local; // where the dashboard keeps the co-op key: the big drive on an Xbox
        {
            const std::wstring big = L"D:\\DevelopmentFiles\\XStation", probe = big + L"\\.write-check";
            const HANDLE h = CreateFile2(probe.c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr);
            if (h != INVALID_HANDLE_VALUE) { CloseHandle(h); DeleteFileW(probe.c_str()); data = big; }
        }
        const std::vector<std::wstring> folders = data == local ? std::vector<std::wstring>{local} : std::vector<std::wstring>{data, local};
        const std::string url = Coop::ServerUrl(data);
        Coop::LockSaved(local, folders);
        Coop::Account account = Coop::Load(local, url);
        if (!account.SignedIn()) {
            std::string tag = account.tag;
            if (tag.empty() && ui) {
                auto to = std::make_shared<Tag>();
                ui.RunAsync(winrt::Windows::UI::Core::CoreDispatcherPriority::Normal, [to] { ReadTag(to); });
                std::unique_lock hold{to->m};
                to->cv.wait_for(hold, std::chrono::seconds(60), [&] { return to->done; });
                tag = to->name;
            }
            if (tag.empty()) error = L"Your gamertag could not be read. In XStation open Details, press the left stick and choose a name once.";
            else {
                const auto r = Coop::SignInAs(url, tag, folders);
                if (!r.ok) error = r.error;
                else { account = r.account; Coop::Save(local, account); }
            }
        }
        if (error.empty() && Coop::MakeEvents(games, title, error)) { std::scoped_lock hold{files}; ok = Coop::WriteSettings(title, account, error); }
    } catch (...) { ok = false; }
    if (!ok && error.empty()) error = L"The online server does not answer. You can still play offline, or try again later.";
    { std::scoped_lock hold{lock}; words = ok ? std::string() : winrt::to_string(error); }
    if (note) note(ok ? "coop_online=ready" : "coop_online=failed");
    state = ok ? 1 : 2;
}

// The engine's side: 1 begins (a run still going is kept), 0 asks. 0 working, 1 ready, 2 failed with words for the player.
inline int __cdecl Online(int op, char* text, size_t size) noexcept {
    if (op == 1) {
        if (state.exchange(0) != 0) {
            ++turn;
            handed = false;
            try { std::thread(Work).detach(); } catch (...) { state = 2; }
        }
        return 0;
    }
    const int now = state.load();
    if (now == 2 && text && size) {
        std::scoped_lock hold{lock};
        const size_t n = (std::min)(size - 1, words.size());
        memcpy(text, words.data(), n);
        text[n] = 0;
    }
    if (now == 1 && !handed.exchange(true)) { // the game reads coop.txt as soon as it hears this
        try {
            std::thread([mine = turn.load()] {
                std::this_thread::sleep_for(std::chrono::seconds(15));
                std::scoped_lock hold{files};
                if (mine == turn.load()) Coop::DropSecret(title);
            }).detach();
        } catch (...) {}
    }
    return now < 0 ? 2 : now;
}

} // namespace CoopHost
