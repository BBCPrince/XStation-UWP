// SPDX-License-Identifier: GPL-2.0-or-later
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <fileapifromapp.h>
#include <bcrypt.h>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Security.Cryptography.h>
#include <winrt/Windows.Security.Cryptography.DataProtection.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Web.h>
#include <winrt/Windows.Web.Http.h>
#include <winrt/Windows.Web.Http.Filters.h>
#include <winrt/Windows.Web.Http.Headers.h>
#include "coop_online.h"
#include "third_party/miniz/miniz.h"
#include "coop_events.inc"

namespace Coop {
namespace {
using namespace winrt;
using namespace winrt::Windows::Data::Json;
using namespace winrt::Windows::Web::Http;

constexpr char kServer[] = "https://138-2-215-66.sslip.io"; // our own; coop-server.txt names another. Its link key comes from /v1/shards.
// The server's own name: it can be pointed at another machine without an XStation update. Calls go there first and to
// kServer when it can't be reached. kServer stays what accounts and keys are filed under, so nobody is signed out.
constexpr char kServerName[] = "https://xstation-coop.duckdns.org";
// What the game says its release is (the server's build check). Empty: "dev", what this build is. Only what the co-op
// team agreed to goes here, or in line 2 of coop-server.txt.
constexpr char kRelease[] = "";
std::string gRelease = kRelease;

constexpr wchar_t kNoAnswer[] = L"The co-op server doesn't answer. Try again in a minute.";
constexpr wchar_t kBusy[] = L"The co-op server is busy. Try again in a minute.";

struct Answer { int status = 0; JsonObject body{nullptr}; };

// https only: the password must never go out in the open. The test build may use this PC's own server.
bool GoodUrl(const std::string& url) {
#ifndef XSTATION_PUBLIC
    if (url.rfind("http://127.0.0.1", 0) == 0) return true;
#endif
    return url.rfind("https://", 0) == 0 && url.size() > 8 && url.find_first_of(" \t@?#", 8) == std::string::npos;
}

// unsent: it surely never got to the server, so asking another address can't do a thing twice.
bool CallAt(const std::string& url, const wchar_t* path, const JsonObject& body, Answer& out, int seconds, bool& unsent) {
    unsent = false;
    if (!GoodUrl(url)) return false;
    try {
        Filters::HttpBaseProtocolFilter filter;
        filter.AllowAutoRedirect(false); // a redirect could take the password elsewhere
        filter.AllowUI(false);
        filter.CacheControl().ReadBehavior(Filters::HttpCacheReadBehavior::NoCache);
        filter.CacheControl().WriteBehavior(Filters::HttpCacheWriteBehavior::NoCache);
        HttpClient http(filter);
        const Windows::Foundation::Uri to(to_hstring(url) + path);
        const auto sent = body ? http.PostAsync(to, HttpStringContent(body.Stringify(), Windows::Storage::Streams::UnicodeEncoding::Utf8, L"application/json"))
                               : http.GetAsync(to);
        if (sent.wait_for(std::chrono::seconds(seconds)) == Windows::Foundation::AsyncStatus::Started) { sent.Cancel(); unsent = !body; return false; }
        const auto reply = sent.GetResults();
        out.status = static_cast<int>(reply.StatusCode());
        const auto text = reply.Content().ReadAsStringAsync().get();
        if (!JsonObject::TryParse(text, out.body)) out.body = JsonObject();
        return true;
    } catch (const hresult_error& e) {
        using Windows::Web::WebErrorStatus;
        const auto why = Windows::Web::WebError::GetStatus(e.code());
        unsent = !body || why == WebErrorStatus::HostNameNotResolved || why == WebErrorStatus::CannotConnect || why == WebErrorStatus::ServerUnreachable ||
                 (why >= WebErrorStatus::CertificateCommonNameIsIncorrect && why <= WebErrorStatus::CertificateIsInvalid);
        return false;
    } catch (...) { unsent = !body; return false; }
}
bool Call(const std::string& url, const wchar_t* path, const JsonObject& body, Answer& out) {
    bool unsent = false;
    if (url != kServer) return CallAt(url, path, body, out, 20, unsent);
    if (CallAt(kServerName, path, body, out, body ? 20 : 8, unsent)) return true;
    if (!unsent) return false;
    out = Answer{};
    return CallAt(kServer, path, body, out, 20, unsent);
}

std::string Str(const JsonObject& o, const wchar_t* key) {
    if (!o || !o.HasKey(key) || o.GetNamedValue(key).ValueType() != JsonValueType::String) return {};
    return to_string(o.GetNamedString(key));
}
double Num(const JsonObject& o, const wchar_t* key, double other = 0) {
    if (!o || !o.HasKey(key) || o.GetNamedValue(key).ValueType() != JsonValueType::Number) return other;
    return o.GetNamedNumber(key);
}
JsonObject Fields(std::initializer_list<std::pair<const wchar_t*, std::string>> list) {
    JsonObject o;
    for (const auto& [key, value] : list) o.Insert(key, JsonValue::CreateStringValue(to_hstring(value)));
    return o;
}

std::wstring Refusal(const Answer& a, const wchar_t* wrong) {
    const std::string why = Str(a.body, L"error"), problem = Str(a.body, L"problem");
    if (a.status == 401) return wrong;
    if (a.status == 429 && why == "wait")
        return L"Too many wrong tries. Wait " + std::to_wstring(static_cast<int>(Num(a.body, L"seconds", 1))) + L" seconds and try again.";
    if (a.status == 429 && why == "signups") return L"Too many new accounts from your internet address. Try again in an hour.";
    if (a.status == 429 || a.status == 503) return kBusy;
    if (a.status == 409) return L"That name is taken. Choose another.";
    if (a.status == 400) {
        if (why == "name") return problem == "length" ? L"A name has 3 to 20 characters." : L"A name can only have letters, digits, _ - and . in it.";
        if (why == "password") {
            if (problem == "short") return L"A password needs at least 10 characters.";
            if (problem == "long") return L"A password can have at most 128 characters.";
            if (problem == "common") return L"That password is too common. Choose another.";
            if (problem == "name") return L"The password can't contain your name.";
        }
    }
    if (a.status == 404) return L"This server has no accounts.";
    return L"The co-op server refused it. Try again.";
}

Result Finish(const std::string& url, bool answered, const Answer& a, const wchar_t* wrong) {
    Result r;
    if (!answered) { r.error = kNoAnswer; return r; }
    r.status = a.status;
    r.account = {url, Str(a.body, L"name"), Str(a.body, L"id"), Str(a.body, L"secret")};
    const auto clean = [](const std::string& s) { return !s.empty() && s.size() < 600 && s.find_first_of("\r\n") == std::string::npos; };
    if (a.status != 200 || !clean(r.account.id) || !clean(r.account.secret)) {
        r.account = {};
        r.error = Refusal(a, wrong);
        return r;
    }
    r.recovery = Str(a.body, L"recovery_code");
    r.ok = true;
    return r;
}

struct Sha {
    BCRYPT_ALG_HANDLE alg{};
    Sha() { BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0); }
    ~Sha() { if (alg) BCryptCloseAlgorithmProvider(alg, 0); }
    bool Of(const void* data, size_t size, uint8_t out[32]) const {
        return alg && BCryptHash(alg, nullptr, 0, static_cast<PUCHAR>(const_cast<void*>(data)), static_cast<ULONG>(size), out, 32) == 0;
    }
};

std::vector<uint8_t> ReadAll(const std::wstring& path) {
    // FromApp: the game may be on a USB drive, which plain opens can't reach.
    const HANDLE h = CreateFileFromAppW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER size{};
    std::vector<uint8_t> all;
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < (16 << 20)) {
        all.resize(static_cast<size_t>(size.QuadPart));
        DWORD got = 0;
        if (!ReadFile(h, all.data(), static_cast<DWORD>(all.size()), &got, nullptr) || got != all.size()) all.clear();
    }
    CloseHandle(h);
    return all;
}
bool WriteAll(const std::wstring& path, const void* data, size_t size) { // whole or not at all
    const std::wstring part = path + L".part";
    {
        std::ofstream f(part.c_str(), std::ios::binary | std::ios::trunc);
        f.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        if (!f.flush()) return false;
    }
    return MoveFileExW(part.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}
uint32_t Be(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
void PutBe(uint8_t* p, uint32_t v) { p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v); }
uint32_t Le(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }

// One event file of the player's game -> the co-op one. row: name[32], SHA-256 of the .dcx, sizes, SHA-256 of the result, orders.
bool Patch(const std::vector<uint8_t>& src, const uint8_t* row, uint32_t orders, const Sha& sha, std::vector<uint8_t>& out) {
    uint8_t hash[32];
    if (src.size() < 0x50 || !sha.Of(src.data(), src.size(), hash) || memcmp(hash, row + 32, 32)) return false;
    const uint32_t before = Le(row + 64), after = Le(row + 68);
    size_t dca = 0;
    for (size_t i = 0; i + 8 < src.size() && i < 0x100; ++i) if (!memcmp(&src[i], "DCA\0", 4)) { dca = i; break; }
    if (!dca || memcmp(src.data(), "DCX\0", 4)) return false;
    const size_t at = dca + Be(&src[dca + 4]);
    const uint32_t packed = Be(&src[0x20]);
    if (at + packed > src.size() || Be(&src[0x1c]) != before) return false;
    std::vector<uint8_t> a(before), b;
    mz_ulong n = before;
    if (mz_uncompress(a.data(), &n, &src[at], packed) != MZ_OK || n != before) return false;
    b.reserve(after);
    const uint8_t *p = row + 108, *end = p + orders;
    if (orders < 4) return false;
    uint32_t count = Le(p);
    for (p += 4; count; --count) {
        if (end - p < 8) return false;
        const uint32_t from = Le(p), size = Le(p + 4);
        p += 8;
        if (b.size() + size > after) return false;
        if (from == 0xFFFFFFFFu) {
            if (static_cast<size_t>(end - p) < size) return false;
            b.insert(b.end(), p, p + size);
            p += size;
        } else {
            if (from > before || size > before - from) return false;
            b.insert(b.end(), a.begin() + from, a.begin() + from + size);
        }
    }
    if (b.size() != after || !sha.Of(b.data(), b.size(), hash) || memcmp(hash, row + 72, 32)) return false;
    mz_ulong bound = mz_compressBound(after);
    out.assign(at + bound, 0);
    memcpy(out.data(), src.data(), at);
    if (mz_compress2(out.data() + at, &bound, b.data(), after, 9) != MZ_OK) return false;
    out.resize(at + bound);
    PutBe(&out[0x1c], after);
    PutBe(&out[0x20], static_cast<uint32_t>(bound));
    return true;
}

bool LinkKey(const std::string& key) {
    return key.size() == 64 && std::all_of(key.begin(), key.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}
bool ShardAddress(const std::string& text, std::string& host, int& port) {
    const auto colon = text.rfind(':');
    if (colon == std::string::npos) return false;
    host = text.substr(0, colon);
    in_addr v4{};
    if (inet_pton(AF_INET, host.c_str(), &v4) != 1) return false;
    port = atoi(text.c_str() + colon + 1);
    return port > 0 && port < 65536;
}
bool Resolve(const std::string& name, std::string& address) {
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data)) return false;
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_INET;
    char text[INET_ADDRSTRLEN]{};
    if (!getaddrinfo(name.c_str(), nullptr, &hints, &found) && found)
        inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(found->ai_addr)->sin_addr, text, sizeof(text));
    if (found) freeaddrinfo(found);
    WSACleanup();
    address = text;
    return !address.empty();
}
} // namespace

bool Account::SignedIn() const {
    if (id.empty() || secret.size() < 8) return false;
    char* end = nullptr;
    const std::string first = secret.substr(0, 8); // when it was issued; it holds 30 days
    const long long issued = strtoll(first.c_str(), &end, 16);
    return end && !*end && static_cast<long long>(time(nullptr)) - issued < 29ll * 24 * 3600;
}

// ---- the lock (2027-01-02) ----
// What is kept of a sign-in is locked with Windows' own data protection, so a copied file is no use on another machine.
// For the machine, not the user: an Xbox may run the app as another system user the next time. Files from before are still
// read and are locked by LockSaved. A lock is opened again before anything is replaced with it; where that doesn't work the
// old unlocked way stays (NotLocked), because losing the name for good would be worse.
namespace {
constexpr char kLock[] = "xs1:";
std::recursive_mutex gFiles; // the saved sign-in files: the app's start, its menu and the game's may want them together
#ifdef XSTATION_LOCK_TEST
int gLockTest = 0; // 1 locking fails, 2 opening fails
#endif
bool IsLocked(const std::string& s) { return s.rfind(kLock, 0) == 0; }

// Waiting isn't allowed on the UI thread, so each goes to a thread of its own.
bool Protection(bool lock, const std::string& in, std::string& out) {
    using namespace Windows::Security::Cryptography;
    using Windows::Security::Cryptography::DataProtection::DataProtectionProvider;
#ifdef XSTATION_LOCK_TEST
    if (gLockTest == (lock ? 1 : 2)) return false;
#endif
    bool ok = false;
    try {
        std::thread([&] {
            try {
                init_apartment(apartment_type::multi_threaded);
                {
                    const auto from = lock ? CryptographicBuffer::CreateFromByteArray({reinterpret_cast<const uint8_t*>(in.data()), static_cast<uint32_t>(in.size())})
                                           : CryptographicBuffer::DecodeFromHexString(to_hstring(in));
                    const auto work = lock ? DataProtectionProvider(L"LOCAL=machine").ProtectAsync(from) : DataProtectionProvider().UnprotectAsync(from);
                    if (work.wait_for(std::chrono::seconds(10)) == Windows::Foundation::AsyncStatus::Started) work.Cancel();
                    else {
                        const auto done = work.GetResults();
                        if (lock) out = to_string(CryptographicBuffer::EncodeToHexString(done));
                        else {
                            com_array<uint8_t> bytes;
                            CryptographicBuffer::CopyToByteArray(done, bytes);
                            out.assign(bytes.begin(), bytes.end());
                        }
                        ok = !out.empty();
                    }
                }
                uninit_apartment();
            } catch (...) { ok = false; }
        }).join();
    } catch (...) { ok = false; }
    return ok;
}
std::string OpenLock(const std::string& stored) { // as it was; empty when it can't be opened
    std::string plain;
    if (!IsLocked(stored)) return stored;
    return Protection(false, stored.substr(sizeof(kLock) - 1), plain) ? plain : std::string();
}
std::string LockUp(const std::string& plain) { // locked, or as it is where the lock doesn't work
    std::string hex;
    if (plain.empty() || IsLocked(plain) || !Protection(true, plain, hex)) return plain;
    const std::string stored = kLock + hex;
    return OpenLock(stored) == plain ? stored : plain;
}
} // namespace

std::string ServerUrl(const std::wstring& dataRoot) {
    std::ifstream f((dataRoot + L"\\coop-server.txt").c_str());
    std::string line;
    if (std::getline(f, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '/')) line.pop_back();
        std::string release;
        if (std::getline(f, release)) {
            while (!release.empty() && (release.back() == '\r' || release.back() == ' ')) release.pop_back();
            if (release.size() <= 40 && release.find_first_of(";=\t") == std::string::npos) gRelease = release;
        }
        if (GoodUrl(line) && line != kServerName) return line;
    }
    return kServer;
}

Account Load(const std::wstring& local, const std::string& url) {
    Account a;
    std::ifstream f((local + L"\\coop-account.txt").c_str());
    std::getline(f, a.url); std::getline(f, a.name); std::getline(f, a.id); std::getline(f, a.secret); std::getline(f, a.tag);
    if (a.url != url) return {};
    a.secret = OpenLock(a.secret); // not to be opened: signed out, and the gamertag signs in again
    return a;
}
bool Save(const std::wstring& local, const Account& a) {
    const std::scoped_lock hold{gFiles};
    const std::string text = a.url + "\n" + a.name + "\n" + a.id + "\n" + LockUp(a.secret) + "\n" + a.tag + "\n";
    return WriteAll(local + L"\\coop-account.txt", text.data(), text.size());
}
void Forget(const std::wstring& local) { DeleteFileW((local + L"\\coop-account.txt").c_str()); }

std::wstring NameProblem(const std::string& name) {
    if (name.size() < 3 || name.size() > 20) return L"A name has 3 to 20 characters.";
    for (const unsigned char c : name) if (c > 126 || !(isalnum(c) || c == '_' || c == '-' || c == '.')) return L"A name can only have letters, digits, _ - and . in it.";
    return {};
}
std::wstring PasswordProblem(const std::string& password, const std::string& name) {
    size_t length = 0; // in characters, not bytes
    for (const unsigned char c : password) length += (c & 0xC0) != 0x80;
    if (length < 10) return L"A password needs at least 10 characters.";
    if (length > 128) return L"A password can have at most 128 characters.";
    auto lower = [](std::string s) { for (char& c : s) c = static_cast<char>(tolower(static_cast<unsigned char>(c))); return s; };
    if (name.size() >= 3 && lower(password).find(lower(name)) != std::string::npos) return L"The password can't contain your name.";
    return {};
}

Result SignUp(const std::string& url, const std::string& name, const std::string& password, const std::atomic<bool>* stop) {
    Result r;
    r.error = NameProblem(name);
    if (r.error.empty()) r.error = PasswordProblem(password, name);
    if (!r.error.empty()) return r;
    Answer a;
    if (!Call(url, L"/bb/auth/challenge", JsonObject(), a)) { r.error = kNoAnswer; return r; }
    const std::string challenge = Str(a.body, L"challenge");
    if (a.status != 200 || challenge.empty()) { r.status = a.status; r.error = Refusal(a, kBusy); return r; }
    const int bits = static_cast<int>(Num(a.body, L"bits"));
    if (bits < 0 || bits > 28) { r.error = kBusy; return r; }
    // A little work the server asks of new accounts, against bots: a nonce whose hash starts with `bits` zero bits.
    std::string lower = name;
    for (char& c : lower) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    std::string text = "bb signup v1|" + challenge + "|" + lower + "|";
    const size_t at = text.size();
    text.resize(at + 8);
    const Sha sha;
    uint8_t hash[32];
    uint64_t nonce = 0;
    for (;; ++nonce) {
        memcpy(&text[at], &nonce, 8);
        if (!sha.Of(text.data(), text.size(), hash)) { r.error = kBusy; return r; }
        if (!bits || !(Be(hash) >> (32 - bits))) break;
        if (stop && !(nonce & 0xFFFF) && *stop) { r.error = L"Stopped."; return r; }
    }
    auto body = Fields({{L"name", name}, {L"password", password}, {L"challenge", challenge}});
    body.Insert(L"nonce", JsonValue::CreateNumberValue(static_cast<double>(nonce)));
    Answer b;
    const bool answered = Call(url, L"/bb/auth/sign-up", body, b);
    return Finish(url, answered, b, L"Wrong name or password.");
}
Result SignIn(const std::string& url, const std::string& name, const std::string& password) {
    Answer a;
    const bool answered = Call(url, L"/bb/auth/sign-in", Fields({{L"name", name}, {L"password", password}}), a);
    return Finish(url, answered, a, L"Wrong name or password.");
}
Result Recover(const std::string& url, const std::string& name, const std::string& code, const std::string& newPassword) {
    Result r;
    r.error = PasswordProblem(newPassword, name);
    if (!r.error.empty()) return r;
    Answer a;
    const bool answered = Call(url, L"/bb/auth/recover", Fields({{L"name", name}, {L"recovery_code", code}, {L"new_password", newPassword}}), a);
    return Finish(url, answered, a, L"Wrong name or recovery code.");
}
void SignOut(const Account& account) {
    Answer a;
    Call(account.url, L"/bb/auth/sign-out", Fields({{L"id", account.id}, {L"secret", account.secret}}), a);
}

// ---- the gamertag as the name (coop_online.h) ----
namespace {
// One line of coop-keys.txt, tabs between. stored: the key as the file has it; key: opened, empty until OpenKey or when it can't be.
struct Key { std::string url, tag, name, key, stored; };
bool OpenKey(Key& k) {
    if (k.key.empty()) k.key = OpenLock(k.stored);
    if (k.key.size() != 64) k.key.clear();
    return !k.key.empty();
}
constexpr wchar_t kKeyFile[] = L"\\coop-keys.txt";

std::string Line(std::string s) { for (char& c : s) if (static_cast<unsigned char>(c) < 32) c = ' '; return s; }
std::vector<Key> ReadKeys(const std::wstring& folder) {
    std::vector<Key> all;
    std::ifstream f((folder + kKeyFile).c_str(), std::ios::binary);
    for (std::string line; std::getline(f, line) && all.size() < 200;) {
        std::istringstream in(line);
        Key k;
        if (std::getline(in, k.url, '\t') && std::getline(in, k.tag, '\t') && std::getline(in, k.name, '\t') && std::getline(in, k.stored) &&
            (k.stored.size() == 64 || IsLocked(k.stored)) && NameProblem(k.name).empty()) all.push_back(k);
    }
    return all;
}
Key FindKey(const std::vector<std::wstring>& folders, const std::string& url, const std::string& tag) {
    Key shut; // there, but it can't be opened: key stays empty, stored doesn't
    for (const auto& folder : folders)
        for (auto& k : ReadKeys(folder)) if (k.url == url && k.tag == tag) { if (OpenKey(k)) return k; shut = k; }
    return shut;
}
bool WriteKeys(const std::wstring& folder, const std::vector<Key>& all) {
    std::string text;
    for (const auto& k : all) text += k.url + "\t" + k.tag + "\t" + k.name + "\t" + k.stored + "\n";
    const std::wstring path = folder + kKeyFile;
    if (WriteAll(path, text.data(), text.size())) return true;
    std::ofstream f(path.c_str(), std::ios::binary | std::ios::trunc); // a drive that can't replace a file by renaming
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
    f.close();
    DeleteFileW((path + L".part").c_str());
    return !f.fail();
}
// In every folder, next to the keys already there, and read back. True when at least one has it.
bool KeepKey(const std::vector<std::wstring>& folders, Key key) {
    const std::scoped_lock hold{gFiles};
    bool kept = false;
    key.stored = LockUp(key.key);
    for (const auto& folder : folders) {
        auto all = ReadKeys(folder);
        const auto at = std::find_if(all.begin(), all.end(), [&](const Key& k) { return k.url == key.url && k.tag == key.tag; });
        if (at != all.end() && OpenKey(*at) && at->name == key.name && at->key == key.key && (IsLocked(at->stored) || !IsLocked(key.stored))) { kept = true; continue; }
        if (at != all.end()) *at = key; else all.push_back(key);
        WriteKeys(folder, all);
        for (auto& k : ReadKeys(folder)) kept |= k.url == key.url && k.tag == key.tag && k.name == key.name && OpenKey(k) && k.key == key.key;
    }
    return kept;
}
std::string NewKey(const std::string& name) { // 256 random bits
    for (int tries = 0; tries < 50; ++tries) {
        uint8_t raw[32];
        if (BCryptGenRandom(nullptr, raw, sizeof(raw), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return {};
        std::string key;
        for (const uint8_t b : raw) { key += "0123456789abcdef"[b >> 4]; key += "0123456789abcdef"[b & 15]; }
        SecureZeroMemory(raw, sizeof(raw));
        if (PasswordProblem(key, name).empty()) return key; // a short name like "Ace" can be in it by chance
    }
    return {};
}
} // namespace

std::string NameFrom(const std::string& gamertag) {
    std::string name;
    for (const unsigned char c : gamertag) {
        if (c < 127 && (isalnum(c) || c == '_' || c == '-' || c == '.')) name += static_cast<char>(c);
        else if (c == ' ' && !name.empty() && name.back() != '_') name += '_';
        else if (c == '#') name += '-'; // Name#1234
    }
    while (!name.empty() && name.back() == '_') name.pop_back();
    if (name.size() > 20) name.resize(20);
    return NameProblem(name).empty() ? name : std::string();
}
std::string NameFor(const std::string& url, const std::string& gamertag, const std::vector<std::wstring>& folders) {
    const Key k = FindKey(folders, url, Line(gamertag));
    return k.name.empty() ? NameFrom(gamertag) : k.name;
}
Result SignInAs(const std::string& url, const std::string& gamertag, const std::vector<std::wstring>& folders) {
    Result r;
    const std::string tag = Line(gamertag), base = NameFrom(gamertag);
    if (base.empty()) { r.error = L"That name can't be used for co-op."; return r; }
    const auto done = [&](Result& got) { got.account.tag = tag; if (got.account.name.empty()) got.account.name = got.account.id; got.recovery.clear(); return got; };
    Key key = FindKey(folders, url, tag);
    std::vector<std::string> names;
    if (key.key.empty() && !key.stored.empty()) { // never a new name over a key that may open tomorrow: the player decides (StartOver)
        r.shut = true;
        r.error = L"This Xbox can't open your saved co-op sign-in right now. In XStation open Details and press the left stick to fix it.";
        return r;
    }
    if (!key.key.empty()) {
        r = SignIn(url, key.name, key.key);
        if (r.ok) { KeepKey(folders, key); return done(r); }
        if (r.status != 401) return r; // no answer or busy: the account may well be there
        names.push_back(key.name);     // never made (its answer was lost before it was), or its name was freed
    }
    for (int n = 1; n <= 8; ++n) { // two requests each: the server takes 30 a minute from one address
        std::string end;
        if (n > 5) { uint16_t v = 0; BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&v), 2, BCRYPT_USE_SYSTEM_PREFERRED_RNG); end = "-" + std::to_string(1000 + v % 9000); }
        else if (n > 1) end = "-" + std::to_string(n);
        const std::string name = base.substr(0, 20 - end.size()) + end;
        if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    }
    for (const auto& name : names) {
        if (key.key.empty() || !PasswordProblem(key.key, name).empty()) key.key = NewKey(name);
        key.url = url; key.tag = tag; key.name = name;
        // Kept before the server hears of it: an answer that gets lost must not lock the player out of the name.
        if (key.key.empty() || !KeepKey(folders, key)) { r = {}; r.error = L"Couldn't save your co-op sign-in. Check the free space."; return r; }
        r = SignUp(url, name, key.key);
        if (r.ok) return done(r);
        if (r.status != 409) return r;
    }
    return r;
}

void LockSaved(const std::wstring& local, const std::vector<std::wstring>& folders) {
    const std::scoped_lock hold{gFiles};
    for (const auto& folder : folders) {
        auto all = ReadKeys(folder);
        bool changed = false;
        for (auto& k : all) if (!IsLocked(k.stored)) { const auto now = LockUp(k.stored); changed |= now != k.stored; k.stored = now; }
        if (!changed) continue;
        WriteKeys(folder, all);
        const auto back = ReadKeys(folder);
        if (back.size() != all.size()) return; // the next folder still has the old ones
        for (size_t i = 0; i < all.size(); ++i) if (back[i].stored != all[i].stored) return;
    }
    std::vector<std::string> line(5);
    {
        std::ifstream f((local + L"\\coop-account.txt").c_str());
        for (auto& l : line) std::getline(f, l);
    }
    if (line[3].empty() || IsLocked(line[3])) return;
    Save(local, {line[0], line[1], line[2], line[3], line[4]});
}
bool NotLocked(const std::vector<std::wstring>& folders) {
    for (const auto& folder : folders) for (const auto& k : ReadKeys(folder)) if (!IsLocked(k.stored)) return true;
    return false;
}
bool StartOver(const std::string& url, const std::string& gamertag, const std::vector<std::wstring>& folders) {
    const std::scoped_lock hold{gFiles};
    const std::string tag = Line(gamertag);
    for (const auto& folder : folders) {
        std::vector<Key> keep, shut;
        for (auto& k : ReadKeys(folder)) (k.url == url && k.tag == tag && !OpenKey(k) ? shut : keep).push_back(k);
        if (shut.empty()) continue;
        std::ofstream old((folder + L"\\coop-keys-old.txt").c_str(), std::ios::binary | std::ios::app); // still locked; put aside, not thrown away
        for (const auto& k : shut) old << k.url << '\t' << k.tag << '\t' << k.name << '\t' << k.stored << '\n';
        if (!old.flush() || !WriteKeys(folder, keep)) return false;
    }
    return true;
}
void DropSecret(const std::wstring& title) {
    std::string text;
    {
        std::ifstream f((title + L"\\coop.txt").c_str(), std::ios::binary);
        for (std::string l; std::getline(f, l);) if (l.rfind("BB_SHADNET_PASSWORD=", 0) != 0) text += l + '\n';
    }
    if (!text.empty()) WriteAll(title + L"\\coop.txt", text.data(), text.size());
}

bool Wanted(const std::wstring& title) {
    std::ifstream f((title + L"\\coop-play.txt").c_str());
    int on = 1; // 2026-12-29: the game itself asks solo or online, so it is on until the player turns it off
    return !(f >> on) || on == 1;
}
bool SetWanted(const std::wstring& title, bool on) {
    if (!on && !WriteAll(title + L"\\coop.txt", "on=0\n", 5)) return false; // also takes the secret out of it
    return WriteAll(title + L"\\coop-play.txt", on ? "1\n" : "0\n", 2);
}

bool MakeEvents(const std::wstring& gameFolder, const std::wstring& title, std::wstring& error) {
    const std::wstring folder = title + L"\\coop-events";
    CreateDirectoryW(folder.c_str(), nullptr);
    std::vector<uint8_t> raw(kCoopEventRaw);
    mz_ulong n = kCoopEventRaw;
    if (mz_uncompress(raw.data(), &n, kCoopEvents, sizeof(kCoopEvents)) != MZ_OK || n != kCoopEventRaw) { error = L"The co-op files in XStation are damaged."; return false; }
    const Sha sha;
    size_t at = 0;
    for (unsigned i = 0; i < kCoopEventCount; ++i) {
        const uint8_t* row = &raw[at];
        const uint32_t orders = Le(row + 104);
        at += 108 + orders;
        const std::string name(reinterpret_cast<const char*>(row));
        const std::wstring wide(name.begin(), name.end());
        const auto made = ReadAll(folder + L"\\" + wide);
        if (made.size() > 0x24 && !memcmp(made.data(), "DCX\0", 4) && Be(&made[0x1c]) == Le(row + 68)) continue; // made earlier
        const auto src = ReadAll(gameFolder + L"\\GameData109\\dvdroot_ps4\\event\\" + wide);
        std::vector<uint8_t> out;
        if (src.empty()) { error = L"Couldn't read the game's event files, so co-op can't start."; return false; }
        if (!Patch(src, row, orders, sha, out)) { error = L"This copy of Bloodborne isn't supported for co-op (its event files differ from version 1.09)."; return false; }
        if (!WriteAll(folder + L"\\" + wide, out.data(), out.size())) { error = L"Couldn't write the co-op files. Check the free space."; return false; }
    }
    return true;
}

bool WriteLate(const std::wstring& title, const Account& account) {
    std::string all = "on=1\nBB_COOP_LATE=1\n";
    if (!account.name.empty() && account.name != account.id) all += "BB_COOP_NAME=" + account.name + '\n';
    return WriteAll(title + L"\\coop.txt", all.data(), all.size());
}

bool WriteSettings(const std::wstring& title, const Account& account, std::wstring& error) {
    if (!account.SignedIn()) { error = L"Sign in to co-op again: open Details, then Co-op."; return false; }
    Answer list;
    if (!Call(account.url, L"/v1/shards", nullptr, list) || (list.status != 200 && list.status != 404)) { error = kNoAnswer; return false; }
    std::string address, key;
    int port = 31314;
    if (list.status == 200) { // several servers: the one this player is on, or the emptiest
        Answer mine;
        Call(account.url, (L"/v1/where?player=" + std::wstring(to_hstring(account.id))).c_str(), nullptr, mine);
        std::string best;
        double load = 2;
        const auto look = [&](const JsonObject& s, bool own) {
            std::string host;
            int p = 0;
            const double room = (std::max)(1.0, Num(s, L"capacity")), players = Num(s, L"players");
            const bool draining = s.HasKey(L"draining") && s.GetNamedValue(L"draining").ValueType() == JsonValueType::Boolean && s.GetNamedBoolean(L"draining");
            if (draining || players >= room || !LinkKey(Str(s, L"key")) || !ShardAddress(Str(s, L"address"), host, p)) return false;
            if (!own && players / room >= load) return false;
            address = host; port = p; key = Str(s, L"key"); load = players / room;
            return true;
        };
        bool found = false;
        try {
            if (mine.status == 200 && mine.body && mine.body.HasKey(L"shard") && mine.body.GetNamedValue(L"shard").ValueType() == JsonValueType::Object)
                found = look(mine.body.GetNamedObject(L"shard"), true);
            if (!found && list.body.HasKey(L"shards") && list.body.GetNamedValue(L"shards").ValueType() == JsonValueType::Array)
                for (const auto& s : list.body.GetNamedArray(L"shards")) if (s.ValueType() == JsonValueType::Object) look(s.GetObject(), false);
        } catch (...) {}
        if (address.empty()) { error = L"The co-op server is full right now. Try again in a minute."; return false; }
    } else {
        std::string host = account.url.substr(account.url.find("//") + 2);
        host = host.substr(0, host.find_first_of(":/"));
        if (!Resolve(host, address)) { error = kNoAnswer; return false; }
    }
    std::ostringstream text;
    text << "on=1\nBB_COOP_LATE=1\nBB_SHADNET_SERVER=" << address << ':' << port << "\nBB_SHADNET_WEBAPI=http://" << address << ":31315\nBB_SHADNET_NPID=" << account.id
         << "\nBB_SHADNET_PASSWORD=" << account.secret << '\n';
    if (!key.empty()) text << "BB_SHADNET_SERVER_KEY=" << key << '\n';
    if (!account.name.empty() && account.name != account.id) text << "BB_COOP_NAME=" << account.name << '\n'; // shown on the friends page
    if (!gRelease.empty()) text << "BB_RELEASE_VERSION=" << gRelease << '\n';
    const std::string all = text.str();
    if (!WriteAll(title + L"\\coop.txt", all.data(), all.size())) { error = L"Couldn't save the co-op settings. Check the free space."; return false; }
    return true;
}

} // namespace Coop
