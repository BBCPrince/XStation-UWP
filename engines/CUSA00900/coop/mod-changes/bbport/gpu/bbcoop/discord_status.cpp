// SPDX-License-Identifier: GPL-2.0-or-later
// Changed for XStation between 2026-12-27 and 2027-01-02, see engines/CUSA00900/coop/README.md.
// XStation: no Discord on the Xbox.
#include "bbcoop/discord_status.h"
namespace CoopDiscord {
std::vector<DiscordAsk> DiscordJoinRequests() { return {}; }
void AnswerDiscordJoinRequest(const std::string&, bool) {}
void StartDiscordStatus() {}
} // namespace CoopDiscord
