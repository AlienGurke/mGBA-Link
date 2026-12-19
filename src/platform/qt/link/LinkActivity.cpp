// mGBA-Link: play time on this PC - placeholder, see LinkActivity.h
// Copyright mGBA-Link contributors, GPL-3.0-or-later (see README).

#include "LinkActivity.h"

namespace Link::Activity
{

// TODO (play-time step): everything below records nothing yet

void SetEnabled(bool) {}
bool Enabled() { return false; }
std::string Folder() { return std::string(); }
std::string OpenDashboard() { return "not available yet"; }
void End() {}
uint64_t PlayingTid() { return 0; }
void Set3dsLogs(uint64_t, int) {}
void SetSend(bool) {}
SyncInfo SyncConfig() { return SyncInfo(); }

}
