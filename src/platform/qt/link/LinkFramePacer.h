// mGBA-Link: an even frame timer for the emulation thread (GPL-3.0-or-later, see README).
//
// Plain mGBA times the emulation by the sound: it runs until the sound buffer is full and then
// waits for the sound device to take the next piece. The frames then come in small bursts
// (two within a few ms, then a gap) - uneven on the PC and for the 3DS - and a small buffer
// runs dry now and then (a crackle). Here the emulation has a bigger sound buffer (6 times
// "audioBuffers") and this timer makes one frame every 1/fps seconds, evenly: it keeps the
// sound buffer about half full by making the frames up to 0.5 % faster or slower (not
// audible), so the sound neither runs dry nor fills up (and never waits for it).
#pragma once

#include <cstdint>
#include <string>

namespace Link
{
namespace FramePacer
{

void SetEnabled(bool on);
bool Enabled();

// emulation thread, at the end of every frame (after it went to the screen and the 3DS):
// waits until the next one is due. active: normal speed with "sync to audio"; fill: sound
// samples the emulation is ahead, buffer: how many it may be ahead at most; fps: the frame
// rate the sound is made for; gaps: how often the sound ran dry since the last call
void FrameDone(bool active, double fill, double buffer, double fps, unsigned gaps);

// HQ sound (MP2K mixer) in use this frame - for the log line
void SetHqSound(bool enabled, bool active, uint32_t underflowsTotal, const char* offWhy = nullptr, uint32_t offValue = 0);

// the sound card took this many samples (at its rate) in so many calls - for the log
void AddConsumed(uint64_t samples, int rate, unsigned calls, const char* driverInfo);

// the HQ mixer's note counters (GBAAudioMixer::events, totals) - for the log
void SetHqEvents(const uint32_t* events, int count, const int32_t (*restarts)[5] = nullptr, uint32_t restartCount = 0, const uint32_t* pulses = nullptr);

// for the log (every 10 s, with the frame line): "" when nothing to say
std::string TakeStats();

}
}
