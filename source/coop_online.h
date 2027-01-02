// XStation (2026-12-28): Bloodborne's online co-op (BBSC / Yharnam Together v1.5.0): the account on the co-op server, the
// co-op event files made from the player's own game, and coop.txt, which the engine reads when the game starts.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <string>
#include <vector>

namespace Coop {

struct Account {
    std::string url, name, id, secret; // the secret is the server's signed 30-day one; the password is never kept
    std::string tag;                   // the gamertag it was made from (SignInAs); empty: a name and password
    bool SignedIn() const;             // there is one, and the server will still take it tomorrow
};
struct Result {
    bool ok = false;
    int status = 0;        // the server's HTTP answer; 0 none
    std::wstring error;    // for the player
    Account account;
    std::string recovery;  // shown once after making an account or a recovery
    bool shut = false;     // there is a saved key, but this machine can't open its lock
};

std::string ServerUrl(const std::wstring& dataRoot);  // the public server, or the https address in coop-server.txt
Account Load(const std::wstring& local, const std::string& url);
bool Save(const std::wstring& local, const Account& account);
void Forget(const std::wstring& local);

// What the server would refuse anyway; empty when fine.
std::wstring NameProblem(const std::string& name);
std::wstring PasswordProblem(const std::string& password, const std::string& name);

// Network calls: never on the UI thread. The password goes in one HTTPS request to the co-op server only.
Result SignUp(const std::string& url, const std::string& name, const std::string& password, const std::atomic<bool>* stop = nullptr);
Result SignIn(const std::string& url, const std::string& name, const std::string& password);
Result Recover(const std::string& url, const std::string& name, const std::string& code, const std::string& newPassword);
void SignOut(const Account& account);

// The gamertag as the co-op name, without a password (2026-12-29). The first time makes the account with a random key;
// the key is kept in coop-keys.txt in every one of `folders` and signs in from then on. The first folder is the one
// that outlives XStation (DevelopmentFiles). A name somebody else has gets a number.
std::string NameFrom(const std::string& gamertag);  // as the server takes it; empty when nothing usable is left
std::string NameFor(const std::string& url, const std::string& gamertag, const std::vector<std::wstring>& folders); // the name it has here, or would ask for
Result SignInAs(const std::string& url, const std::string& gamertag, const std::vector<std::wstring>& folders);

// The saved sign-in is locked to this machine (Windows data protection).
void LockSaved(const std::wstring& local, const std::vector<std::wstring>& folders); // locks what an older XStation saved; never on the UI thread
bool NotLocked(const std::vector<std::wstring>& folders); // the lock doesn't work here: the keys are kept unlocked
bool StartOver(const std::string& url, const std::string& gamertag, const std::vector<std::wstring>& folders); // only when the player says so: puts a key aside that can't be opened
void DropSecret(const std::wstring& title);           // coop.txt without the sign-in, once the game has read it

bool Wanted(const std::wstring& title);               // Titles\<id>: co-op is on in XStation
bool SetWanted(const std::wstring& title, bool on);   // off also turns coop.txt off
bool MakeEvents(const std::wstring& gameFolder, const std::wstring& title, std::wstring& error); // once; then only checks
// Before the game starts: coop.txt without the server or the sign-in. The game's menu asks for the rest (coop_host.h).
bool WriteLate(const std::wstring& title, const Account& account);
// Asks the server where to play and writes coop.txt. False: nothing written, error says why.
bool WriteSettings(const std::wstring& title, const Account& account, std::wstring& error);

} // namespace Coop
