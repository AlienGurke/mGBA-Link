// mGBA-Link: play time on this PC (for Dashboard-Link) - the interface LinkClient uses.
// Copyright mGBA-Link contributors, GPL-3.0-or-later (see README).
//
// TODO (play-time step): record GBA play time like melonDS-Link's LinkActivity.cpp
// (%APPDATA%\3DS-Link\activity\pc-<id>\mgba.bin) and tell the 3DS the running game.
// Until then nothing is recorded: Enabled() is false and PlayingTid() is 0.

#pragma once

#include <cstdint>
#include <string>

namespace Link::Activity
{

void SetEnabled(bool on);
bool Enabled();
std::string Folder();
// writes and opens the dashboard; returns an error text, empty when it worked
std::string OpenDashboard();

// the session ends (mGBA closes)
void End();

// The game running now (0 = none / paused): told to the 3DS (LINK_CMD_PLAYING).
uint64_t PlayingTid();
// The 3DS's answer: 1 = it notes the game in its own Activity Log, 0 = this PC counts it,
// -1 = not known yet; kEveryGame: for all games
constexpr uint64_t kEveryGame = ~0ull;
void Set3dsLogs(uint64_t titleId, int logs);

// "Send play time to the 3DS"
void SetSend(bool on);
// what the exchange with the 3DS needs to know about this PC
struct SyncInfo { std::string root, pcId, pcName; bool send = true; };
SyncInfo SyncConfig();

}
