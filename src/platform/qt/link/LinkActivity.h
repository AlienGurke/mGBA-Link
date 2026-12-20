// mGBA-Link: play time on this PC, for Dashboard-Link.
// Copyright mGBA-Link contributors, GPL-3.0-or-later (see README).
//
// The same format as melonDS-Link and Azahar-Link (one file per emulator, shared pc.txt and
// titles.txt):
//   %APPDATA%\3DS-Link\activity\pc-<id>\mgba.bin
//   header "3DSLPCPL", u32 version 2, u32 entry size 32
//   entry: u64 title id, u32 start (local time, seconds since 1.1.2000), u32 seconds played,
//          u32 game code, u16 flags (1 = with a 3DS, 2 = ended normally), u16 reserved,
//          u64 console id (with flag 1)
// A GBA game gets the title id Advance Menu gives it on the 3DS ("GBA\0" + the game code of
// the ROM header, or "GBA-" + crc32 of the lowercased file name), so Dashboard-Link puts it
// together with Advance Menu's gba.bin. Pauses are not counted. GBA games never go into the
// 3DS's own Activity Log: played with the 3DS, this PC keeps the session (flag 1 + console).

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace Link::Activity
{

void SetEnabled(bool on);
bool Enabled();
std::string Folder();
// writes dashboard.html (Dashboard-Link with everything in "activity" inside) next to
// "activity" and opens it in the browser; returns an error text, empty when it worked
std::string OpenDashboard();

// --- the game (emulation thread; nothing here waits for files or the network) ---
// a GBA game was loaded: `header` its ROM from 0 (at least 0xB0 bytes, else no game code),
// `baseName` its file name without folder and extension (as mGBA names its saves)
void GameStarted(const uint8_t* header, size_t len, const char* baseName);
// after each frame of that game: it runs (no frame for a second = paused)
void FrameDone();
// the game ended (or another core / no GBA game runs)
void GameEnded();

// the session ends (mGBA closes): the open session is written, the background thread stops
void End();

// the title id Advance Menu gives this ROM (0 = none)
uint64_t GbaTitleId(const uint8_t* header, size_t len, const std::string& fileName);

// The game running now (0 = none / paused): told to the 3DS (LINK_CMD_PLAYING).
uint64_t PlayingTid();
// The 3DS's answer: 1 = it notes the game in its own Activity Log, 0 = this PC counts it,
// -1 = not known yet; kEveryGame: for all games (an older 3DS app: this PC counts them).
// For GBA games the 3DS answers 0 (they never go into its Activity Log).
constexpr uint64_t kEveryGame = ~0ull;
void Set3dsLogs(uint64_t titleId, int logs);

// "Send play time to the 3DS" (on by default)
void SetSend(bool on);
bool Send();
// what the exchange with the 3DS needs to know about this PC
struct SyncInfo { std::string root, pcId, pcName; bool send = true; };
SyncInfo SyncConfig();

}
