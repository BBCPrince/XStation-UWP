// SPDX-License-Identifier: GPL-2.0-or-later
// XStation (2026-12-29): the menu over the game: the friends and the party. The game's own title choice decides: Play Online
// signs in, Play Offline plays without any of this. The co-op mod's own screen
// needs its renderer; this one only uses its interface (bbcoop.h) and draws text and shapes. Nothing here contacts the
// co-op server before the player picks "Play Online".
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include "bbcoop.h"
#include "imgui.h"
#include "font/serif.inc"   // Noto Serif (SIL Open Font License 1.1), plain letters only: the headings
#include "font/skyline.inc" // the town in the background
// The keyboard box (bbgpu.cpp; the character's name is typed in it too). Poll: 0 open, 1 typed, 2 cancelled.
extern "C" int bbgpu_text_input_begin(const char* initial, const char* prompt, uint32_t max_length);
extern "C" int bbgpu_text_input_poll(char* out, uint64_t size);
// np_handler.cpp: signs in and out on a thread of its own. State: 0 offline, 1 signing in, 2 in, 3 did not work, 4 signing out.
extern "C" { void xs_coop_connect(void); int xs_coop_connect_state(void); void xs_coop_disconnect(void); }
// XStation: op 1 starts getting this player ready for the server (gamertag, account, event files, coop.txt); op 0 asks how far
// it is: 0 working, 1 ready, 2 failed with words for the player in `text`. Without it coop.txt is used as it is.
typedef int (*XsCoopHost)(int op, char* text, size_t size);
static std::atomic<XsCoopHost> coop_host{nullptr};
extern "C" __declspec(dllexport) void xs_coop_set_host(XsCoopHost host) { coop_host = host; }
static std::atomic<bool> solo{false}; // this save plays without the server
extern "C" int xs_coop_solo(void) { return solo ? 1 : 0; }

namespace {
enum : unsigned { Up = 0x10, Right = 0x20, Down = 0x40, Left = 0x80, Circle = 0x2000, Cross = 0x4000, Square = 0x8000, Touch = 0x100000 };
using Clock = std::chrono::steady_clock; using std::chrono::seconds; using std::chrono::milliseconds;
bool On() {
    static const bool on = [] { const char* v = std::getenv("SHADPS4_BLOODBORNE_SEAMLESS_COOP"); return v && v[0] == '1'; }();
    return on;
}
std::atomic<bool> shown{false}, trip{false}; // as the last picture had them: the pad is ours
std::atomic<unsigned> pressed{0};            // presses not handled yet
std::atomic<bool> keyboard{false};           // our keyboard box is open
bbcoop_lobby lobby{};                        // the present thread's from here on
bool online = false;                         // signed in as the page came up: the friends; else the save just loads
std::string focus, said; Clock::time_point said_until{};
struct Button { std::string key, name; float x, y, w, h; bool enabled; std::function<void()> act, other = {}; std::string hint = {}; };
struct Question { std::string title, text, yes; std::function<void()> act; std::string also = {}; std::function<void()> act2 = {}; } question;
void Say(const std::string& t, int s = 8) { said = t; said_until = Clock::now() + seconds(s); }
void Ask(int action, const std::string& id = "") { bbcoop_lobby_request(action, id.c_str()); }
// Blocking (our server: block557/server.py): a player this one blocked is at the end of its friends with this relation.
enum { Block = 30, Unblock = 31, IsBlocked = 5 };
const char* const BlockText = " never joins you, invites you or finds you again. They are not told. You can unblock them in your friends list.";
std::map<std::string, std::string> met; // who was in this player's party since the game started: id, name
void DoBlock(const std::string& id, const std::string& name) { std::printf("Co-op: blocks a player\n"); Ask(Block, id); Say(name + " is blocked."); }
void AskBlock(const std::string& id, const std::string& name) { question = {"Block " + name + "?", name + BlockText, "Block", [=] { DoBlock(id, name); }}; }
void AskUnblock(const std::string& id, const std::string& name) { question = {"Unblock " + name + "?", "You can play together again. To be friends, one of you sends a new request.", "Unblock", [=] { Ask(Unblock, id); Say(name + " is unblocked."); }}; }
std::string Env(const char* name) { const char* v = std::getenv(name); return v ? v : ""; }
std::string MyName() { const std::string n = Env("BB_COOP_NAME"); return n.empty() ? "You" : n; }
std::string Lower(std::string t) { for (char& c : t) if (c >= 'A' && c <= 'Z') c = char(c + 32); return t; }
std::string Hunters(int n) { return n == 1 ? "1 hunter" : std::to_string(n) + " hunters"; }
// A gamertag as the server has it (XStation's coop_online.cpp NameFrom).
std::string NameFrom(const std::string& tag) {
    std::string name;
    for (const unsigned char c : tag) {
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '-' || c == '.') name += char(c);
        else if (c == ' ' && !name.empty() && name.back() != '_') name += '_';
        else if (c == '#') name += '-';
    }
    while (!name.empty() && name.back() == '_') name.pop_back();
    if (name.size() > 20) name.resize(20);
    return name;
}
bool Has(const bbcoop_lobby_entry* list, int count, const std::string& id) {
    for (int i = 0; i < count; ++i) if (id == list[i].id && list[i].relation != IsBlocked) return true;
    return false;
}

// ---- solo or online ----
// The co-op event files (BB_COOP_EVENTS) are read by the game after this menu closed: only for an online game.
void Events(bool use) {
    static const std::string before = Env("BB_COOP_EVENTS"); std::string folder;
    if (use) {
        folder = before;
        if (folder.empty()) if (FILE* f = std::fopen("coop-events\\common.emevd.dcx", "rb")) {
            std::fclose(f); char full[1024]; if (_fullpath(full, "coop-events", sizeof full)) folder = full;
        }
    }
    _putenv_s("BB_COOP_EVENTS", folder.c_str());
    std::printf("Co-op: event files %s\n", folder.empty() ? "of the game" : "for co-op");
}
void ReadSettings() { // coop.txt again, as the start of the game reads it (uwp_runtime_entry.c); values are never logged
    if (FILE* f = std::fopen("coop.txt", "r")) {
        char line[1024];
        while (std::fgets(line, sizeof line, f)) {
            line[std::strcspn(line, "\r\n")] = 0; char* v = std::strchr(line, '='); if (!v) continue;
            *v++ = 0; if (!std::strncmp(line, "BB_SHADNET_", 11) || !std::strcmp(line, "BB_COOP_NAME")) _putenv_s(line, v);
        }
        std::fclose(f);
    }
}
bool chosen = false; // Play Online or Log In was picked since the last load: the title asks again after every game
enum class Link { Off, Host, SignIn, Lobby, In } link = Link::Off;
Clock::time_point link_since{}; std::string link_failed;
void LinkTo(Link to) { link = to; link_since = Clock::now(); }
void GoOnline() { link_failed.clear(); said.clear(); const XsCoopHost h = coop_host; if (h) { char t[8]; h(1, t, sizeof t); } LinkTo(Link::Host); std::printf("Co-op: online picked\n"); }
void GoOffline(const std::string& why = "") {
    link_failed = why; LinkTo(Link::Off); online = false; focus.clear(); xs_coop_disconnect();
    if (!why.empty()) std::printf("Co-op: not online: %s\n", why.c_str());
}
std::string Problem() {
    char server[96] = "", reason[256] = "";
    switch (bbcoop_sign_in_problem(server, sizeof server, reason, sizeof reason)) {
    case BBCOOP_SIGN_IN_WRONG_LOGIN: return "The online server did not take your sign-in. Open Online co-op in XStation's Details and sign in again.";
    case BBCOOP_SIGN_IN_REFUSED: return std::string("The online server refused this game: ") + reason;
    default: return "The online server does not answer. You can still play offline, or try again later.";
    }
}
void LinkTick() {
    const auto now = Clock::now();
    if (link == Link::Host) {
        char text[512] = ""; const XsCoopHost h = coop_host; const int state = h ? h(0, text, sizeof text) : 1;
        if (state == 2) GoOffline(text[0] ? text : Problem());
        else if (state == 1 && xs_coop_connect_state() != 4) {
            ReadSettings();
            if (Env("BB_SHADNET_NPID").empty()) GoOffline("Your gamertag could not be read. Open Online co-op in XStation's Details once to set it up.");
            else { xs_coop_connect(); LinkTo(Link::SignIn); }
        }
    } else if (link == Link::SignIn) {
        const int state = xs_coop_connect_state();
        if (state == 2) LinkTo(Link::Lobby); else if (state == 3) GoOffline(Problem());
    } else if (link == Link::Lobby) {
        if (lobby.signed_in) { LinkTo(Link::In); online = true; focus.clear(); std::printf("Co-op: online\n"); }
        else if (now - link_since > seconds(20)) GoOffline(Problem());
    }
}

// ---- starting and joining: one press, the steps of the mod's teams behind it ----
enum class Want { None, Host, Any, Join, Accept } want = Want::None;
std::string want_id, want_name, want_invite; int step = 0; Clock::time_point step_since{}, sent_at{};
void Step(int n) { step = n; step_since = Clock::now(); sent_at = {}; }
void Begin(Want w, const std::string& id = "", const std::string& name = "") { want = w; want_id = id; want_name = name; want_invite.clear(); said.clear(); Step(0); std::printf("Co-op: wants %d\n", int(w)); }
void Stop(const std::string& why = "") { if (want != Want::None && lobby.in_team) Ask(BBCOOP_TEAM_LEAVE); want = Want::None; if (!why.empty()) { Say(why); std::printf("Co-op: stopped: %s\n", why.c_str()); } }
bool Again(int ms) { const auto now = Clock::now(); if (now - sent_at < milliseconds(ms)) return false; sent_at = now; return true; }
void WantTick() {
    if (want == Want::None || lobby.menu) return;
    const auto waited = Clock::now() - step_since;
    if (!lobby.signed_in) { if (waited > seconds(20)) Stop("The connection was lost. Try again."); return; }
    if (step == 0) { // out of an old party first, then the request
        if (lobby.in_team) { if (Again(3000)) Ask(BBCOOP_TEAM_LEAVE); if (waited > seconds(12)) Stop("The old party could not be left. Try again."); return; }
        if (want == Want::Host) Ask(BBCOOP_TEAM_CREATE);
        else if (want == Want::Join) Ask(BBCOOP_TEAM_ASK_JOIN, want_id);
        else if (want == Want::Accept) Ask(BBCOOP_TEAM_ACCEPT, want_id);
        else if (lobby.quick_match) Ask(BBCOOP_TEAM_QUICK_MATCH);
        else {
            const bbcoop_lobby_open* best = nullptr;
            for (int i = 0; i < lobby.open_count; ++i) if (lobby.open_teams[i].open && (!best || lobby.open_teams[i].members > best->members)) best = &lobby.open_teams[i];
            if (best) Ask(BBCOOP_TEAM_ASK_JOIN, best->id); else Ask(BBCOOP_TEAM_CREATE);
        }
        Step(1);
    } else if (step == 1) {
        if (lobby.in_team) Step(2);
        else if (lobby.notice[0] && waited > seconds(1)) Stop(lobby.notice);
        else if (waited > seconds(12)) Stop(want == Want::Join || want == Want::Accept ? want_name + "'s game could not be joined. Try again." : "Your game could not be started. Try again.");
    } else if (step == 2) {
        if (!lobby.in_team) { Stop("That game has ended."); return; }
        if (lobby.leader) {
            const int mode = want == Want::Any ? BBCOOP_JOIN_OPEN : BBCOOP_JOIN_INVITE_ONLY;
            if (lobby.join != mode) { if (Again(1500)) Ask(BBCOOP_TEAM_OPEN, std::to_string(mode)); }
            else if (lobby.world != -1) { if (Again(1500)) Ask(BBCOOP_TEAM_WORLD); } // from this player's own save, as it is now
            else {
                if (!want_invite.empty()) { Ask(BBCOOP_TEAM_INVITE, want_invite); want_invite.clear(); }
                bool all = true; for (int i = 0; i < lobby.member_count; ++i) all = all && (lobby.members[i].ready || lobby.members[i].state == BBCOOP_LOBBY_PLAYING);
                if (lobby.started || all) { Events(true); solo = false; chosen = false; bbcoop_team_choose(BBCOOP_TEAM_GO_START); Step(3); return; }
            }
            if (waited > seconds(15)) Stop("Your game could not be started. Try again.");
        } else if (lobby.started) { Events(true); solo = false; chosen = false; bbcoop_team_choose(BBCOOP_TEAM_GO_START); Step(3); }
        else if (waited > seconds(90)) Stop("The other hunter has not started yet. Try again later.");
    } else if (waited > seconds(25)) Stop("Your game could not be started. Try again.");
}
void PlaySolo() { Events(false); solo = true; chosen = false; link_failed.clear(); if (link != Link::Off) GoOffline(); std::printf("Co-op: solo picked\n"); bbcoop_team_choose(BBCOOP_TEAM_GO_ALONE); }

// ---- friends: by gamertag, which on our server is the account's name ----
std::map<std::string, Clock::time_point> invited; // whom, until when the row says so
std::string looking, adding, add_name; bool look_sent = false; Clock::time_point look_since{}, add_since{};
void AskFriend(const std::string& id, const std::string& name) { adding = id; add_name = name; add_since = Clock::now(); Ask(BBCOOP_TEAM_FRIEND_ADD, id); }
void Look(const std::string& name) {
    looking = name; look_since = Clock::now(); Say("Looking for " + name + "...");
    // Asked for the same name before: its old answer goes first, or it would be taken for the new one.
    look_sent = Lower(lobby.search_query) != Lower(name); Ask(BBCOOP_TEAM_SEARCH, look_sent ? name : std::string());
}
void AddFriend() {
    if (bbgpu_text_input_begin("", "Your friend's gamertag. They get a request, and you are friends once they accept.", 32)) keyboard = true;
    else Say("The keyboard could not be opened. Try again.");
}
std::string party_invite; Clock::time_point party_until{};
void Invite(const std::string& id, const std::string& name) {
    invited[id] = Clock::now() + seconds(60);
    if (lobby.in_team) { Ask(BBCOOP_TEAM_INVITE, id); Say(name + " is invited."); }
    else if (!lobby.menu) { Begin(Want::Host, "", name); want_invite = id; }
    else { Ask(BBCOOP_TEAM_CREATE); party_invite = id; party_until = Clock::now() + seconds(12); Say("One moment..."); } // on their own after leaving: a new party in the running game
}
void PartyTick() {
    if (party_invite.empty() || !lobby.menu) return;
    if (lobby.in_team) { Ask(BBCOOP_TEAM_INVITE, party_invite); party_invite.clear(); bbcoop_team_join_hunt(""); bbcoop_team_menu(0); }
    else if (Clock::now() > party_until) { party_invite.clear(); Say("The party could not be made. Try again."); }
}
// Every picture of the screen. True: the keyboard is open or was just closed, so the presses are not for this screen.
bool Friends() {
    static Clock::time_point closed{}; const auto now = Clock::now();
    if (keyboard) {
        char text[256] = ""; const int state = bbgpu_text_input_poll(text, sizeof text);
        if (!state) return true;
        keyboard = false; closed = now;
        if (state == 1) {
            const std::string name = NameFrom(text);
            if (name.size() < 3) Say("Type the whole gamertag, at least 3 letters or digits.");
            else if (Lower(name) == Lower(MyName())) Say("That is you.");
            else Look(name);
        }
    }
    if (!looking.empty()) {
        const bool there = Lower(lobby.search_query) == Lower(looking);
        if (!look_sent && !there) { look_sent = true; Ask(BBCOOP_TEAM_SEARCH, looking); }
        else if (look_sent && there) {
            const std::string name = looking; looking.clear();
            Say("No one called " + name + " has played online yet. Check the spelling.", 12);
            for (int i = 0; i < lobby.search_count; ++i) if (Lower(lobby.search[i].name) == Lower(name)) {
                const auto& e = lobby.search[i];
                if (e.relation == BBCOOP_FRIEND_SELF) Say("That is you.");
                else if (e.relation == BBCOOP_FRIEND_YES) Say(std::string(e.name) + " is your friend already.");
                else if (e.relation == IsBlocked) { said.clear(); AskUnblock(e.id, e.name); }
                else if (e.relation == BBCOOP_FRIEND_SENT) Say(std::string(e.name) + " has not answered your request yet.");
                else AskFriend(e.id, e.name);
                break;
            }
        } else if (now - look_since > seconds(8)) { looking.clear(); Say("The online server did not answer. Try again."); }
    }
    if (!adding.empty()) {
        if (Has(lobby.friends, lobby.friend_count, adding)) { Say("You and " + add_name + " are friends now."); adding.clear(); }
        else if (Has(lobby.sent, lobby.sent_count, adding)) { Say("Friend request sent to " + add_name + "."); adding.clear(); }
        else if (now - add_since > seconds(8)) adding.clear(); // refused: the server's words are on the screen
    }
    return now - closed < milliseconds(500);
}

// ---- drawing: everything is measured on a 1600 x 900 picture ----
struct Art {
    ImDrawList* d; ImFont *body, *head; float s, ox, oy;
    ImVec2 P(float x, float y) const { return {ox + x * s, oy + y * s}; }
    void Text(ImFont* f, float px, float x, float y, ImU32 c, const std::string& t, float wrap = 0) const { d->AddText(f, px * s, P(x, y), c, t.c_str(), nullptr, wrap * s); }
    float Wide(ImFont* f, float px, const std::string& t) const { return f->CalcTextSizeA(px * s, FLT_MAX, 0, t.c_str()).x / s; }
    float High(ImFont* f, float px, const std::string& t, float wrap) const { return f->CalcTextSizeA(px * s, FLT_MAX, wrap * s, t.c_str()).y / s; }
    std::string Fit(ImFont* f, float px, std::string t, float w) const { // too long: cut, never in the middle of a letter
        if (Wide(f, px, t) <= w) return t;
        while (!t.empty() && Wide(f, px, t + "...") > w) { while (!t.empty() && (t.back() & 0xC0) == 0x80) t.pop_back(); if (!t.empty()) t.pop_back(); }
        return t + "...";
    }
    void Rect(float x, float y, float w, float h, ImU32 fill, ImU32 edge) const { d->AddRectFilled(P(x, y), P(x + w, y + h), fill, 8 * s); d->AddRect(P(x, y), P(x + w, y + h), edge, 8 * s, 0, 2.4f * s); }
    void Dot(float x, float y, ImU32 c) const { d->AddCircleFilled(P(x, y), 8 * s, c, 20); }
};
constexpr ImU32 Gold = IM_COL32(234, 217, 174, 255), Dim = IM_COL32(179, 154, 99, 255), Line = IM_COL32(141, 118, 71, 255), White = IM_COL32(239, 233, 220, 255), Soft = IM_COL32(185, 178, 163, 255),
    Faint = IM_COL32(140, 135, 125, 255), Panel = IM_COL32(22, 23, 29, 238), Edge = IM_COL32(44, 43, 46, 255), Here = IM_COL32(122, 90, 38, 255), HereEdge = IM_COL32(227, 194, 124, 255),
    Green = IM_COL32(111, 179, 106, 255), Yellow = IM_COL32(224, 180, 88, 255), Gray = IM_COL32(102, 100, 95, 255);
void Avatar(const Art& a, float x, float y, float r, const std::string& name, bool off = false) {
    static const ImU32 back[] = {IM_COL32(36, 64, 74, 255), IM_COL32(60, 51, 87, 255), IM_COL32(90, 42, 42, 255), IM_COL32(74, 58, 28, 255), IM_COL32(38, 70, 52, 255), IM_COL32(74, 44, 66, 255)};
    unsigned h = 2166136261u; for (const unsigned char c : name) h = (h ^ c) * 16777619u; h ^= h >> 15; h *= 0x2c1b3c6du; h ^= h >> 12;
    a.d->AddCircleFilled(a.P(x + r, y + r), r * a.s, off ? IM_COL32(34, 34, 38, 255) : back[h % 6], 40);
    size_t n = 1; while (n < name.size() && (name[n] & 0xC0) == 0x80) ++n;
    std::string t = name.substr(0, n); if (n == 1 && !t.empty() && t[0] >= 'a' && t[0] <= 'z') t[0] = char(t[0] - 32);
    const float px = r * 0.95f; a.Text(a.body, px, x + r - a.Wide(a.body, px, t) / 2, y + r - px * 0.58f, off ? IM_COL32(154, 150, 141, 255) : White, t);
}
void Shapes(const Art& a, const float* p, ImU32 c) { // the towers are not convex: ImGui's concave filler, without its soft edge lines
    const auto flags = a.d->Flags; a.d->Flags &= ~ImDrawListFlags_AntiAliasedFill;
    while (*p > 0) { const int n = int(*p++); for (int i = 0; i < n; ++i, p += 2) a.d->PathLineTo(a.P(p[0], p[1])); a.d->PathFillConcave(c); }
    a.d->Flags = flags;
}
void Background(const Art& a, ImVec2 size, bool over_game) {
    a.d->AddRectFilled(ImVec2(0, 0), size, IM_COL32(16, 18, 25, over_game ? 236 : 255));
    a.d->AddCircleFilled(a.P(1290, 752), 150 * a.s, IM_COL32(27, 28, 36, 255), 80); a.d->AddCircleFilled(a.P(1290, 752), 112 * a.s, IM_COL32(120, 110, 87, 255), 80);
    Shapes(a, sky0, IM_COL32(21, 22, 29, 255)); Shapes(a, sky1, IM_COL32(8, 8, 11, 255));
    a.d->AddRectFilled(ImVec2(0, a.P(0, 855).y), size, IM_COL32(8, 8, 11, 255));
}
void Title(const Art& a, const std::string& small, const std::string& big) {
    a.Text(a.head, 30, 80, 48, Dim, small); a.Text(a.head, 84, 78, 78, Gold, big);
    a.d->AddLine(a.P(80, 206), a.P(320, 206), Line, 2 * a.s); a.d->AddLine(a.P(368, 206), a.P(608, 206), Line, 2 * a.s);
    a.d->AddQuadFilled(a.P(344, 194), a.P(356, 206), a.P(344, 218), a.P(332, 206), Dim);
}
void Card(const Art& a, const Button& b, bool here, const std::string& text, bool big) {
    a.Rect(b.x, b.y, b.w, b.h, here ? Here : Panel, here ? HereEdge : Edge);
    const float px = big ? 46 : 37, top = b.y + (b.h - (px * 1.36f + 34)) / 2; const ImU32 c = !b.enabled ? Faint : here ? IM_COL32(255, 248, 232, 255) : White;
    a.Text(a.head, px, b.x + 26, top, c, b.name); a.Text(a.body, 25, b.x + 27, top + px * 1.36f + 2, here ? IM_COL32(243, 227, 189, 255) : Soft, text);
}
void Small(const Art& a, const Button& b, bool here, const std::string& text) {
    a.Rect(b.x, b.y, b.w, b.h, here ? Here : Panel, here ? HereEdge : Edge); a.Text(a.body, 28, b.x + (b.w - a.Wide(a.body, 28, text)) / 2, b.y + (b.h - 34) / 2, White, text);
}
float Key(const Art& a, float x, char k, const std::string& t) { // the pad's button and what it does; returns where the next goes
    const ImU32 c = k == 'A' ? IM_COL32(125, 187, 91, 255) : k == 'B' ? IM_COL32(221, 106, 92, 255) : IM_COL32(95, 155, 224, 255);
    a.d->AddCircleFilled(a.P(x + 20, 847), 20 * a.s, c, 32); const std::string l(1, k); a.Text(a.body, 26, x + 20 - a.Wide(a.body, 26, l) / 2, 832, IM_COL32(11, 12, 16, 255), l);
    a.Text(a.body, 27, x + 52, 831, IM_COL32(201, 194, 178, 255), t); return x + 52 + a.Wide(a.body, 27, t) + 46;
}

// What the page has: buttons to choose, and how each is drawn.
struct Page { std::string title; std::vector<Button> b; std::vector<std::function<void(const Art&, bool)>> draw; std::vector<std::function<void(const Art&)>> paint; std::string back; };
void Put(Page& p, Button b, std::function<void(const Art&, bool, const Button&)> how) { p.draw.push_back([b, how](const Art& a, bool here) { how(a, here, b); }); p.b.push_back(std::move(b)); }
void PutCard(Page& p, Button b, const std::string& text, bool big = false) { Put(p, std::move(b), [text, big](const Art& a, bool here, const Button& me) { Card(a, me, here, text, big); }); }
int scroll = 0;
void Me(Page& p) {
    p.paint.push_back([](const Art& a) {
        const std::string me = MyName(); Avatar(a, 80, 712, 34, me); a.Text(a.body, 30, 168, 712, White, a.Fit(a.body, 30, me, 440));
        a.Dot(176, 763, lobby.signed_in ? Green : Yellow); a.Text(a.body, 25, 194, 747, Soft, lobby.signed_in ? "Connected" : "Connection lost, trying again");
    });
}
// The gold box: who invites this player, else who wants to be a friend; one at a time. Returns where the page goes on.
float News(Page& p, float y) {
    if (!lobby.signed_in || (!lobby.invite_count && !lobby.request_count)) return y;
    const bool invite = lobby.invite_count > 0; const auto& e = invite ? lobby.invites[0] : lobby.requests[0]; const std::string id = e.id, name = e.name;
    const bool here = lobby.menu && lobby.playing, stuck = invite && here && lobby.in_hunt; // in a party's world already: only the title can change that
    const int more = lobby.invite_count + lobby.request_count - 1; const float x = 696, w = 824, h = 108, buttons = stuck ? 160 : 316;
    p.paint.push_back([=](const Art& a) {
        a.Rect(x, y, w, h, IM_COL32(29, 26, 20, 238), Dim); Avatar(a, x + 24, y + 20, 34, name);
        a.Text(a.body, 30, x + 112, y + 17, White, a.Fit(a.body, 30, name, w - 130 - buttons));
        a.Text(a.body, 25, x + 112, y + 56, Soft, a.Fit(a.body, 25, std::string(stuck ? "invites you. Go to the title to join" : invite ? "invites you to play" : "wants to be friends") + (more ? ", " + std::to_string(more) + " more" : ""), w - 130 - buttons));
    });
    std::string who = invite ? "" : id; // an invite names the team: its leader is found among the players
    if (invite) for (int i = 0; i < lobby.player_count; ++i) if (name == lobby.players[i].name) who = lobby.players[i].id;
    const auto small = [&](const std::string& key, const std::string& t, float bx, std::function<void()> act) {
        Put(p, {key + id, t + " " + name, bx, y + 25, 146, 58, true, std::move(act), who.empty() ? std::function<void()>{} : [who, name] { AskBlock(who, name); }, "Block"}, [t](const Art& a, bool on, const Button& me) { Small(a, me, on, t); }); };
    if (!stuck) small("y", "Accept", x + w - 324, [=] { if (!invite) AskFriend(id, name); else if (here) { Events(true); bbcoop_team_join_hunt(id.c_str()); bbcoop_team_menu(0); } else Begin(Want::Accept, id, name); });
    small("n", "Decline", x + w - 166, [=] { Ask(invite ? BBCOOP_TEAM_DECLINE : BBCOOP_TEAM_FRIEND_DECLINE, id); });
    return y + h + 30;
}
void FriendList(Page& p, float y) {
    struct Row { std::string id, name, text, pill; ImU32 dot; bool sent; int kind = 0; }; /* kind 1: played with, 2: blocked */ std::vector<Row> rows; int on = 0; const auto now = Clock::now();
    const int most = lobby.team_size > 0 ? lobby.team_size : BBCOOP_LOBBY_TEAM; const bool full = lobby.in_team && lobby.member_count >= most;
    for (int i = 0; i < lobby.friend_count; ++i) {
        const auto& f = lobby.friends[i]; Row r{f.id, f.name, "Offline", "", Gray, false};
        if (f.state != BBCOOP_LOBBY_OFFLINE) ++on;
        if (f.relation == IsBlocked) continue;
        if (f.in_my_team && lobby.menu) continue; // in the row of the party above
        const auto told = invited.find(r.id); const bool just = told != invited.end() && told->second > now;
        if (f.state != BBCOOP_LOBBY_OFFLINE) {
            const bool with = f.team_members > 0; r.dot = with || f.state == BBCOOP_LOBBY_PLAYING ? Green : Yellow;
            r.text = with ? "Playing, " + Hunters(f.team_members) : f.state == BBCOOP_LOBBY_PLAYING ? "Playing" : "Online, not playing";
            if (with && !lobby.menu) { if (f.team_members < most) r.pill = "Join"; else r.text += ", full"; }
            else if (!full) r.pill = just ? "Invited" : "Invite";
        }
        rows.push_back(r);
    }
    for (int i = 0; i < lobby.sent_count; ++i) rows.push_back({lobby.sent[i].id, lobby.sent[i].name, "Asked, no answer yet", "", Gray, true});
    const auto blocked = [](const std::string& id) { for (int i = 0; i < lobby.friend_count; ++i) if (id == lobby.friends[i].id) return lobby.friends[i].relation == IsBlocked; return false; };
    for (const auto& [id, name] : met) {
        bool here = Has(lobby.friends, lobby.friend_count, id) || Has(lobby.sent, lobby.sent_count, id) || Has(lobby.requests, lobby.request_count, id) || blocked(id);
        for (int i = 0; lobby.in_team && i < lobby.member_count; ++i) here = here || id == lobby.members[i].id;
        if (!here) rows.push_back({id, name, "Played with you", "Add friend", Gray, false, 1});
    }
    for (int i = 0; i < lobby.friend_count; ++i) if (lobby.friends[i].relation == IsBlocked) rows.push_back({lobby.friends[i].id, lobby.friends[i].name, "Blocked", "Unblock", Gray, false, 2});
    const float top = y + 54, high = 91, step = 104; const int fit = std::max(1, int((800 - top) / step)), n = int(rows.size());
    for (int i = 0; i < n; ++i) if (focus == "f" + rows[i].id) { if (i < scroll) scroll = i; if (i >= scroll + fit) scroll = i - fit + 1; }
    scroll = std::clamp(scroll, 0, std::max(0, n - fit));
    const int from = scroll; const std::string count = std::to_string(on) + " online";
    p.paint.push_back([=](const Art& a) {
        a.Text(a.head, 43, 696, y - 10, Gold, "Friends"); a.Text(a.body, 26, 1520 - a.Wide(a.body, 26, count), y + 6, Soft, count);
        if (!n) a.Text(a.body, 28, 696, top + 12, Soft, !lobby.signed_in ? "" : lobby.friend_count ? "Your friends are all in your party." : "No friends here yet. Choose Add a friend and type their gamertag. They need XStation too.", 800);
        if (from > 0) a.d->AddTriangleFilled(a.P(1108, top - 6), a.P(1096, top - 16 + 12), a.P(1084, top - 6), Dim), a.d->AddTriangleFilled(a.P(1096, top - 18), a.P(1108, top - 6), a.P(1084, top - 6), Dim);
        if (from + fit < n) { const float b = top + fit * step - 6; a.d->AddTriangleFilled(a.P(1084, b), a.P(1108, b), a.P(1096, b + 12), Dim); }
    });
    // One row more on both sides than there is room for is not drawn, but the pad reaches it and the list moves.
    for (int i = std::max(0, from - 1); i < std::min(n, from + fit + 1); ++i) {
        const Row r = rows[i]; const bool seen = i >= from && i < from + fit;
        Button b{"f" + r.id, (r.pill.empty() ? "Friend" : r.pill == "Add friend" ? "Befriend" : r.pill) + " " + r.name, 696, top + (i - from) * step, 824, high, !r.pill.empty(), {}};
        if (r.kind == 1) { b.act = [r] { AskFriend(r.id, r.name); }; b.other = [r] { AskBlock(r.id, r.name); }; b.hint = "Block"; }
        else if (r.kind == 2) b.act = [r] { AskUnblock(r.id, r.name); };
        else if (r.pill == "Join") b.act = [r] { Begin(Want::Join, r.id, r.name); };
        else if (!r.pill.empty()) b.act = [r] { Invite(r.id, r.name); };
        if (!r.kind && r.sent) { b.other = [r] { question = {"Take back the request?", r.name + " no longer sees your friend request.", "Take back", [r] { Ask(BBCOOP_TEAM_FRIEND_REMOVE, r.id); }}; }; b.hint = "Take back"; }
        else if (!r.kind) {
            b.other = [r] { question = {r.name, "Remove: you are not friends any more.\nBlock: " + r.name + BlockText, "Remove", [r] { Ask(BBCOOP_TEAM_FRIEND_REMOVE, r.id); }, "Block", [r] { DoBlock(r.id, r.name); }}; };
            b.hint = "Remove or block";
        }
        Put(p, std::move(b), [r, seen](const Art& a, bool here, const Button& me) {
            if (!seen) return;
            const bool off = r.dot == Gray; a.Rect(me.x, me.y, me.w, me.h, here ? Here : Panel, here ? HereEdge : Edge); Avatar(a, me.x + 24, me.y + 12, 34, r.name, off);
            a.Text(a.body, 30, me.x + 112, me.y + 9, off && !here ? IM_COL32(169, 165, 155, 255) : White, a.Fit(a.body, 30, r.name, 500));
            a.Dot(me.x + 120, me.y + 64, r.dot); a.Text(a.body, 25, me.x + 138, me.y + 48, here ? IM_COL32(243, 227, 189, 255) : Soft, r.text);
            if (r.pill.empty()) return;
            const float w = a.Wide(a.body, 27, r.pill) + 48, x = me.x + me.w - 24 - w; a.d->AddRect(a.P(x, me.y + 23), a.P(x + w, me.y + 68), here ? HereEdge : Line, 23 * a.s, 0, 2.4f * a.s); a.Text(a.body, 27, x + 24, me.y + 29, Gold, r.pill);
        });
    }
}
void OnlinePage(Page& p) {
    p.title = "Online"; const bool in = lobby.signed_in != 0;
    if (in) PutCard(p, {"play", "Play", 80, 247, 528, 129, true, [] { Begin(Want::Host); }}, "Your game. Friends can join", true);
    else PutCard(p, {"solo", "Play offline", 80, 247, 528, 129, true, PlaySolo}, "Without the online server", true); // the connection was lost here: the save can still be played
    PutCard(p, {"any", "Play with anyone", 80, 390, 528, 118, in, [] { Begin(Want::Any); }}, "Meet other hunters");
    PutCard(p, {"add", "Add a friend", 80, 522, 528, 118, in, AddFriend}, "Type their gamertag");
    Me(p); FriendList(p, News(p, 54));
}
void PartyPage(Page& p) {
    p.title = "Party"; p.back = "Back to game"; float y = 247;
    PutCard(p, {"close", "Back to game", 80, y, 528, 129, true, [] { bbcoop_team_menu(0); }}, "Keep playing", true); y += 143;
    if (lobby.in_team) {
        PutCard(p, {"leave", "Leave party", 80, y, 528, 118, true, [] { question = {"Leave the party?", "You stop playing together. You go on alone.", "Leave", [] { Ask(BBCOOP_TEAM_LEAVE); }}; }}, "Stop playing together"); y += 132;
    }
    PutCard(p, {"add", "Add a friend", 80, y, 528, 118, lobby.signed_in != 0, AddFriend}, "Type their gamertag");
    Me(p); y = News(p, 54);
    const int most = std::clamp(lobby.team_size > 0 ? lobby.team_size : BBCOOP_LOBBY_TEAM, 1, int(BBCOOP_LOBBY_TEAM)), n = lobby.in_team ? std::min(lobby.member_count, most) : 1;
    static bbcoop_team_load load; const bool loading = bbcoop_team_load_view(&load) != 0; const float gap = 13, w = (824 - gap * (most - 1)) / most, top = y + 54;
    const std::string count = std::to_string(n) + " of " + std::to_string(most);
    p.paint.push_back([=](const Art& a) { a.Text(a.head, 43, 696, y - 10, Gold, "Your party"); a.Text(a.body, 26, 1520 - a.Wide(a.body, 26, count), y + 6, Soft, count); });
    for (int i = 0; i < most; ++i) {
        const float x = 696 + i * (w + gap); std::string id, name = "Open", state; ImU32 dot = 0;
        if (i < n) {
            const bool me = !lobby.in_team || !std::strcmp(lobby.members[i].id, lobby.me); id = lobby.in_team ? lobby.members[i].id : ""; name = me ? "You" : lobby.members[i].name;
            bool ready = !lobby.in_team || lobby.members[i].state == BBCOOP_LOBBY_PLAYING; if (loading) for (int k = 0; k < load.count; ++k) if (name == load.rows[k].name && load.rows[k].stage < 3) ready = false;
            state = lobby.in_team && !i ? "Host" : ready ? "Playing" : "Joining"; dot = ready ? Green : Yellow;
        }
        const std::string face = name == "You" ? MyName() : name; const bool taken = i < n;
        const auto how = [=](const Art& a, bool here) {
            const float r = 43, cx = x + w / 2;
            if (taken) { a.Rect(x, top, w, 186, here ? Here : Panel, here ? HereEdge : Edge); Avatar(a, cx - r, top + 19, r, face); }
            else {
                for (float q = 6; q < w - 6; q += 18) for (const float qy : {top, top + 186}) a.d->AddLine(a.P(x + q, qy), a.P(x + std::min(q + 10, w - 6), qy), IM_COL32(74, 70, 60, 255), 2.4f * a.s);
                for (float q = 6; q < 180; q += 18) for (const float qx : {x, x + w}) a.d->AddLine(a.P(qx, top + q), a.P(qx, top + std::min(q + 10, 180.f)), IM_COL32(74, 70, 60, 255), 2.4f * a.s);
                for (int k = 0; k < 18; ++k) { const float b = k * 0.349066f; a.d->PathArcTo(a.P(cx, top + 19 + r), r * a.s, b, b + 0.19f, 4); a.d->PathStroke(IM_COL32(109, 101, 84, 255), 0, 2.4f * a.s); }
                a.Text(a.body, 38, cx - a.Wide(a.body, 38, "+") / 2, top + 38, IM_COL32(168, 156, 128, 255), "+");
            }
            const std::string t = a.Fit(a.body, 26, name, w - 14); a.Text(a.body, 26, cx - a.Wide(a.body, 26, t) / 2, top + 112, taken ? White : IM_COL32(168, 156, 128, 255), t);
            if (dot) { const float sw = a.Wide(a.body, 23, state) + 24; a.Dot(cx - sw / 2 + 8, top + 160, dot); a.Text(a.body, 23, cx - sw / 2 + 24, top + 145, Soft, state); }
        };
        if (taken && lobby.in_team && name != "You") {
            const bool host = lobby.leader != 0;
            const auto out = [id, name, host] {
                if (host) question = {name, "Remove: " + name + " leaves your party.\nBlock: " + name + " leaves too, and" + BlockText, "Remove", [id] { Ask(BBCOOP_TEAM_REMOVE, id); }, "Block", [id, name] { DoBlock(id, name); }};
                else question = {"Block " + name + "?", "You leave this party. " + name + BlockText, "Block", [id, name] { DoBlock(id, name); }};
            };
            Put(p, {"m" + id, "Member " + name, x, top, w, 186, false, {}, out, host ? "Remove or block" : "Block"}, [how](const Art& a, bool here, const Button&) { how(a, here); });
        } else p.paint.push_back([how](const Art& a) { how(a, false); });
    }
    FriendList(p, top + 186 + 32);
}
// A box over the page: a question, or what is going on.
void Over(const Art& a, ImVec2 size, const std::string& title, const std::string& text, const std::vector<std::string>& choices, int at) {
    a.d->AddRectFilled(ImVec2(0, 0), size, IM_COL32(8, 8, 11, 170)); const float w = 760, x = 420, h = 116 + a.High(a.body, 28, text, w - 80) + (choices.empty() ? 20 : 106), y = 430 - h / 2;
    a.Rect(x, y, w, h, IM_COL32(24, 24, 30, 255), Dim); a.Text(a.head, 42, x + 40, y + 24, Gold, title); a.Text(a.body, 28, x + 40, y + 92, White, text, w - 80);
    for (int i = 0; i < int(choices.size()); ++i) Small(a, {"", "", x + 40 + i * 240.f, y + h - 86, 224, 60, true, {}}, i == at, choices[i]);
}
// The next button in the way the stick points: the nearest one that lies there.
int Next(const std::vector<Button>& b, int at, unsigned way) {
    const bool side = way == Left || way == Right; const float sign = way == Up || way == Left ? -1.f : 1.f; const auto& m = b[at]; int best = at; float cost = 1e9f;
    const auto gap = [](float a0, float a1, float b0, float b1) { return std::max(0.f, std::max(b0 - a1, a0 - b1)); };
    for (int i = 0; i < int(b.size()); ++i) {
        const auto& o = b[i]; if (i == at) continue;
        const float along = sign * (side ? (o.x + o.w / 2) - (m.x + m.w / 2) : (o.y + o.h / 2) - (m.y + m.h / 2)); if (along < 8) continue;
        const float off = side ? gap(m.y, m.y + m.h, o.y, o.y + o.h) : gap(m.x, m.x + m.w, o.x, o.x + o.w); if (!side && off > 0) continue; // up and down stay in the column
        if (side && gap(m.x, m.x + m.w, o.x, o.x + o.w) <= 0) continue;
        const float mid = side ? std::abs((o.y + o.h / 2) - (m.y + m.h / 2)) : std::abs((o.x + o.w / 2) - (m.x + m.w / 2)), c = along + off * 4 + mid * 0.3f;
        if (c < cost) { cost = c; best = i; }
    }
    return best;
}
ImFont* Head() { // added when it is first needed; ImGui 1.92 makes the letters as they are drawn
    static ImFont* f = [] { ImFontConfig c; c.FontDataOwnedByAtlas = false; return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(serif_ttf), sizeof serif_ttf, 32, &c); }();
    return f ? f : ImGui::GetFont();
}
Art Canvas(ImVec2 size) { const float s = std::min(size.x / 1600, size.y / 900); return {ImGui::GetForegroundDrawList(), ImGui::GetFont(), Head(), s, (size.x - 1600 * s) / 2, (size.y - 900 * s) / 2}; }
void Screen(ImVec2 size, unsigned keys) {
    const Art a = Canvas(size); static std::string page_before; static int choice = 0;
    if (Friends()) keys = 0;
    LinkTick(); WantTick(); PartyTick();
    Page p; if (lobby.menu) PartyPage(p); else OnlinePage(p);
    if (p.title != page_before) { if (!page_before.empty()) keys = 0; page_before = p.title; focus.clear(); scroll = 0; question = {}; }
    int at = 0; for (int i = 0; i < int(p.b.size()); ++i) if (p.b[i].key == focus) at = i;
    if (!focus.empty() && p.b[at].key != focus) keys &= ~(Cross | Square); // what was chosen went away under the press
    const bool waits = want != Want::None && !lobby.menu, asks = question.act != nullptr;
    static const bool tell = std::getenv("BB_COOP_TEST_SCREEN") != nullptr;
    if (tell && asks) if (FILE* f = std::fopen("coop-press.txt", "r")) { const int c = std::fgetc(f); std::fclose(f); if (c >= '0' && c <= '2') { std::remove("coop-press.txt"); choice = c - '0'; keys = Cross; std::printf("Co-op test: answers %d\n", choice); } }
    if (asks) {
        const int last = question.act2 ? 2 : 1;
        if (keys & Left) choice = choice ? choice - 1 : last;
        if (keys & Right) choice = choice < last ? choice + 1 : 0;
        if (keys & Circle) question = {};
        else if (keys & Cross) { const auto act = choice == 2 ? question.act2 : choice ? question.act : std::function<void()>{}; question = {}; if (act) act(); }
        keys = 0;
    } else if (waits) { if (keys & Circle) Stop(); keys = 0; }
    else for (const unsigned way : {Up, Down, Left, Right}) if (keys & way) at = Next(p.b, at, way);
    // Tests only (BB_COOP_TEST_SCREEN=1): the page's lines in the log whenever they change, and coop-press.txt ("x Friend": the
    // key and the start of a name) presses one of them.
    if (tell && !asks && !waits) if (FILE* f = std::fopen("coop-press.txt", "r")) {
        char t[96] = ""; const bool got = std::fgets(t, sizeof t, f) != nullptr; std::fclose(f); std::remove("coop-press.txt"); t[std::strcspn(t, "\r\n")] = 0;
        if (got && std::strlen(t) > 2) for (int i = 0; i < int(p.b.size()); ++i) if (!p.b[i].name.rfind(t + 2, 0)) { at = i; keys = t[0] == 'x' ? Square : Cross; std::printf("Co-op test: %s\n", t); break; }
    }
    focus = p.b[at].key;
    if (tell) {
        std::string all = "[" + p.title + (waits ? ", busy" : asks ? ", asks: " + question.title : "") + "]"; if (!link_failed.empty()) all += "\n   . " + link_failed; if (!said.empty() && Clock::now() < said_until) all += "\n   . " + said;
        for (int i = 0; i < int(p.b.size()); ++i) all += std::string("\n   ") + (i == at ? "> " : "  ") + p.b[i].name + (p.b[i].enabled ? "" : " (off)");
        static std::string before; if (all != before) { before = all; std::printf("Co-op screen: %s\n", all.c_str()); std::fflush(stdout); }
    }
    Background(a, size, lobby.menu != 0);
    Title(a, "Bloodborne", "Online");
    for (const auto& f : p.paint) f(a);
    for (int i = 0; i < int(p.b.size()); ++i) p.draw[i](a, i == at && !asks && !waits);
    const Button& b = p.b[at]; float x = 80;
    if (asks) {
        x = Key(a, x, 'A', "Choose"); Key(a, x, 'B', "Back"); std::vector<std::string> answers{question.act2 ? "Cancel" : "Keep", question.yes};
        if (question.act2) answers.push_back(question.also);
        if (question.yes == "Block" || question.yes == "Unblock") answers[0] = "Cancel";
        Over(a, size, question.title, question.text, answers, choice);
    }
    else if (waits) {
        Key(a, x, 'B', "Cancel"); const bool join = want == Want::Join || want == Want::Accept;
        Over(a, size, join ? "Joining " + a.Fit(a.head, 42, want_name, 480) : want == Want::Any ? "Finding hunters" : "Starting your game", step == 2 && lobby.in_team && !lobby.leader && !lobby.started ? "Waiting for " + want_name + " to start." : "One moment...", {}, 0);
    } else {
        if (b.enabled) x = Key(a, x, 'A', "Choose");
        if (!p.back.empty()) x = Key(a, x, 'B', p.back);
        if (b.other) x = Key(a, x, 'X', b.hint);
        const std::string note = !said.empty() && Clock::now() < said_until ? said : lobby.signed_in && (online || lobby.menu) ? std::string(lobby.notice) : "";
        if (!note.empty()) { const float room = 1520 - x; const std::string t = a.Fit(a.body, 27, note, 1440); // too long for the line of the buttons: its own line above
            const bool above = a.Wide(a.body, 27, t) > room; const float w = a.Wide(a.body, 27, t), y = above ? 776 : 831; if (above) a.d->AddRectFilled(a.P(1520 - w - 16, y - 6), a.P(1536, y + 40), IM_COL32(16, 18, 25, 250), 6 * a.s); a.Text(a.body, 27, 1520 - w, y, Gold, t); }
        if ((keys & Square) && b.other) { choice = 0; const auto act = b.other; act(); }
        else if ((keys & Cross) && b.enabled && b.act) { choice = 0; const auto act = b.act; act(); }
        else if (keys & Circle) { if (lobby.menu) bbcoop_team_menu(0); }
    }
}
// ---- the title: the game asks for the sign-in once Play Online or Log In is chosen, and waits as long as it hears "busy" ----
enum class SignIn { Idle, Asked, In, Failed }; std::atomic<SignIn> title{SignIn::Idle};
void TitleTick(ImVec2 size, unsigned keys) { // present thread, while the game waits
    static SignIn before = SignIn::Idle; const bool first = before != SignIn::Asked; before = title; if (title != SignIn::Asked) return;
    if (!bbcoop_lobby_view(&lobby) || (link != Link::Lobby && link != Link::In)) lobby.signed_in = 0;
    if (first) { link_failed.clear(); if (link == Link::Off) GoOnline(); keys = 0; }
    LinkTick(); const Art a = Canvas(size); static Clock::time_point since{}; if (first) since = Clock::now();
    if (link == Link::In) { solo = false; chosen = true; before = SignIn::In; title = SignIn::In; return; }
    if (link == Link::Off) { // did not work: why, in our words; the game goes on as offline
        const std::string why = link_failed.empty() ? "You are not online." : link_failed; const float h = a.High(a.body, 28, why, 680);
        static std::string told; if (told != why) { told = why; std::printf("Co-op screen: [Not online] %s\n", why.c_str()); }
        a.Rect(420, 430, 760, h + 190, IM_COL32(24, 24, 30, 250), Dim); a.Text(a.head, 42, 460, 452, Gold, "Playing offline"); a.Text(a.body, 28, 460, 520, White, why, 680); a.Text(a.body, 28, 460, 560 + h, Gold, "A: OK");
        if (keys & (Cross | Circle)) { told.clear(); chosen = false; before = SignIn::Failed; title = SignIn::Failed; }
        return;
    }
    if (Clock::now() - since < milliseconds(300)) return; // a quick one needs no box
    a.Rect(420, 430, 760, 190, IM_COL32(24, 24, 30, 250), Dim); a.Text(a.head, 42, 460, 452, Gold, "Connecting..."); a.Text(a.body, 28, 460, 514, White, "Signing in to the online server"); a.Text(a.body, 28, 460, 566, Gold, "B: cancel");
    if (keys & Circle) GoOffline("You stopped connecting. You can still play offline, or choose Log In to try again.");
}

void Box(ImVec2 size, const std::string& t, const std::string& u) {
    const Art a = Canvas(size); a.Rect(425, 612, 750, u.empty() ? 66 : 104, IM_COL32(16, 18, 25, 225), Line);
    a.Text(a.body, 28, 450, 626, White, a.Fit(a.body, 28, t, 700)); if (!u.empty()) a.Text(a.body, 24, 450, 668, Soft, a.Fit(a.body, 24, u, 700));
}
// While playing online: an invite or a friend request that came since the menu was last up. Looked at once a second.
std::string news; Clock::time_point news_until{};
bool Fresh() {
    static std::set<std::string> seen; static Clock::time_point next{}; static bbcoop_lobby now_lobby; static bool first = true;
    if (solo || link == Link::Off) return false;
    const auto now = Clock::now();
    if (now >= next) {
        next = now + seconds(1);
        if (bbcoop_lobby_view(&now_lobby) && now_lobby.signed_in) {
            std::set<std::string> have; std::string fresh;
            for (int i = 0; i < now_lobby.request_count; ++i) { const std::string k = std::string("r") + now_lobby.requests[i].id; have.insert(k); if (!seen.contains(k)) fresh = std::string(now_lobby.requests[i].name) + " wants to be friends"; }
            for (int i = 0; i < now_lobby.invite_count; ++i) { const std::string k = std::string("i") + now_lobby.invites[i].id; have.insert(k); if (!seen.contains(k)) fresh = std::string(now_lobby.invites[i].name) + " invites you to play"; }
            seen = std::move(have);
            if (!fresh.empty() && !first && !shown && now_lobby.playing) { news = fresh; news_until = now + seconds(7); std::printf("Co-op: news shown\n"); }
            first = false;
            for (int i = 0; now_lobby.in_team && i < now_lobby.member_count; ++i) if (std::strcmp(now_lobby.members[i].id, now_lobby.me) && (met.size() < 12 || met.contains(now_lobby.members[i].id))) met[now_lobby.members[i].id] = now_lobby.members[i].name;
        }
    }
    return now < news_until && !shown;
}
} // namespace

// The pad, from the game's own reads (runtime_pad.c): 1 while the screen takes it. `left`: the stick, y + 256 * x.
extern "C" int xs_team_pad(unsigned buttons, int left) {
    if (!On()) return 0;
    static std::mutex m; std::scoped_lock lock{m}; const int left_y = left & 255, left_x = left >> 8 & 255;
    if (left_y < 60) buttons |= Up;
    if (left_y > 196) buttons |= Down;
    if (left_y >= 60 && left_y <= 196) { if (left_x < 60) buttons |= Left; if (left_x > 196) buttons |= Right; }
    static unsigned last = 0; static Clock::time_point touch_since{}, repeat{};
    const auto now = Clock::now();
    unsigned edge = buttons & ~last;
    if (edge) repeat = now + milliseconds(420);
    else if ((buttons & (Up | Down)) && now > repeat) { edge = buttons & (Up | Down); repeat = now + milliseconds(110); }
    if ((edge & Touch) != 0) touch_since = now;
    const bool held = (buttons & last & Touch) != 0 && touch_since.time_since_epoch().count() && now - touch_since > milliseconds(900);
    last = buttons;
    if (shown || trip || title == SignIn::Asked) { pressed.fetch_or(edge); if (shown || title == SignIn::Asked) return 1; }
    else if (held && !solo) { touch_since = {}; static bbcoop_lobby now_lobby; if (bbcoop_lobby_view(&now_lobby) && now_lobby.playing) bbcoop_team_menu(2); } // the View button held: the party
    return trip ? 1 : 0;
}
// Is there anything to draw? (present thread, every picture)
extern "C" int xs_team_wanted(void) {
    if (!On()) return 0;
    if (bbcoop_team_screen() || keyboard || shown || trip || title == SignIn::Asked) return 1; // shown: once more after it went away, so the pad is given back
    if (solo) return 0;
    static bbcoop_team_load load; static bbcoop_team_travel travel;
    return Fresh() || bbcoop_team_load_view(&load) || bbcoop_team_travel_view(&travel) ? 1 : 0;
}
extern "C" void xs_team_draw(void) {
    if (!On()) return;
    if (title == SignIn::Asked) { TitleTick(ImGui::GetIO().DisplaySize, pressed.exchange(0)); return; }
    const bool screen = bbcoop_team_screen() != 0 && bbcoop_lobby_view(&lobby) != 0;
    if (link != Link::Lobby && link != Link::In) lobby.signed_in = 0; // what the lobby said before this player went offline
    bbcoop_team_load load{}; bbcoop_team_travel travel{};
    const bool loading = !screen && !solo && bbcoop_team_load_view(&load) != 0, asks = !screen && !solo && !loading && bbcoop_team_travel_view(&travel) != 0;
    if (screen && !shown) { pressed = 0; question = {}; if (!lobby.menu) { solo = false; want = Want::None; online = chosen && link == Link::In; } focus.clear(); std::printf("Co-op: team screen up\n"); }
    if (!screen && shown) { want = Want::None; std::printf("Co-op: team screen closed\n"); }
    const bool trip_asks = asks && travel.question != 0;
    if (trip_asks && !trip) pressed = 0;
    shown = screen; trip = trip_asks;
    // A press meant for the title must not choose something here (BB_COOP_TEST_HOLD: longer, for a test's picture).
    static Clock::time_point up_since{}; static bool was_up = false;
    static const int hold_ms = [] { const char* v = std::getenv("BB_COOP_TEST_HOLD"); return v ? std::atoi(v) : 400; }();
    if (screen && !was_up) up_since = Clock::now();
    was_up = screen;
    if (screen && Clock::now() - up_since < milliseconds(hold_ms)) pressed = 0;
    if (!screen && keyboard) Friends(); // the screen went away under the open keyboard: its answer is still taken
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    if (!screen && !loading && !asks) { if (Fresh()) Box(size, news, "Hold the View button to answer"); return; }
    const unsigned keys = pressed.exchange(0);
    if (screen) {
        if (!lobby.menu && !online) { static Clock::time_point next{}; static const bool slow = std::getenv("BB_COOP_TEST_HOLD") != nullptr; if (Clock::now() >= next && (!slow || Clock::now() - up_since > milliseconds(hold_ms))) { next = Clock::now() + seconds(1); PlaySolo(); } return; } // Play Offline: the save just loads
        Screen(size, keys); return;
    }
    if (loading) {
        const Art a = Canvas(size); Background(a, size, false); Title(a, "Bloodborne", "Online"); float y = 252;
        static const char* const stage[] = {"Waiting", "Loading", "Joining", "Ready"};
        for (int i = 0; i < load.count; ++i, y += 112) {
            const auto& r = load.rows[i]; Avatar(a, 80, y, 34, r.name); a.Text(a.body, 30, 168, y - 2, White, a.Fit(a.body, 30, r.name, 320));
            const std::string t = stage[std::clamp(r.stage, 0, 3)]; a.Text(a.body, 25, 608 - a.Wide(a.body, 25, t), y + 2, Soft, t);
            a.d->AddRectFilled(a.P(168, y + 46), a.P(608, y + 56), Edge, 5 * a.s); a.d->AddRectFilled(a.P(168, y + 46), a.P(168 + 4.4f * std::clamp(r.percent, 0, 100), y + 56), Dim, 5 * a.s);
        }
        return;
    }
    const std::string left = std::to_string(int(travel.seconds_left)) + " s";
    if (travel.question == 1) Box(size, "Take the whole party with you?", "A: together     B: alone     " + left);
    else if (travel.question == 2) Box(size, std::string(travel.from) + " wants the party to travel", "A: yes     B: no     " + left);
    else if (travel.waiting) Box(size, "Waiting for the party's answer", left);
    else Box(size, travel.notice == 1 ? std::string(travel.from) + " said no to the trip" : std::string(travel.from) + "'s trip is off", "");
    if (trip_asks && (keys & (Cross | Circle))) bbcoop_team_travel_answer(keys & Cross ? 1 : 0);
}

// The game's title, every frame of its sign-in step (0x01C41250, hooked in bloodborne_patches.cpp): 0 it waits, 1 it asks for
// itself (signed in), 2 not online, already told.
extern "C" int xs_title_sign_in(void) {
    if (!On() || !std::getenv("BB_COOP_LATE")) return 1;
    switch (title.load()) {
    case SignIn::Idle: title = SignIn::Asked; std::printf("Co-op: the title asks for the sign-in\n"); return 0;
    case SignIn::Asked: return 0;
    case SignIn::In: title = SignIn::Idle; std::printf("Co-op: the title goes on online\n"); return 2;
    default: title = SignIn::Idle; std::printf("Co-op: the title goes on offline\n"); return 2;
    }
}
