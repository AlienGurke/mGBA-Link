/* Copyright (c) 2013-2014 Jeffrey Pfau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#ifndef SDL_AUDIO_H
#define SDL_AUDIO_H

#include <mgba-util/common.h>

CXX_GUARD_START

#include <mgba/core/log.h>

#include <SDL.h>
// Altivec sometimes defines this
#ifdef vector
#undef vector
#endif
#ifdef bool
#undef bool
#define bool _Bool
#endif

mLOG_DECLARE_CATEGORY(SDL_AUDIO);

struct mSDLAudio {
	// Input
	size_t samples;
	unsigned sampleRate;

	// State
	SDL_AudioSpec desiredSpec;
	SDL_AudioSpec obtainedSpec;
	struct mSDLAudioLink* link;   // mGBA-Link: the open sound output (sdl-audio.c)

	struct mCore* core;
	struct mCoreSync* sync;

	// mGBA-Link: fast forward at the same pitch (of this device: every window has its own)
	void* stretcher;         // see mSDLAudioStretcher
	int16_t* stretchIn;
	float stretchDue;        // samples still to be taken at the set speed
	bool counted;            // (in the number of open devices)
	bool stretching;
	bool smooth;             // the next piece does not follow the last one (faded in)
	short lastOut[2];
};

struct mCoreThread;
bool mSDLInitAudio(struct mSDLAudio* context, struct mCoreThread*);
void mSDLDeinitAudio(struct mSDLAudio* context);
void mSDLPauseAudio(struct mSDLAudio* context);
void mSDLResumeAudio(struct mSDLAudio* context);

// mGBA-Link: how often the sound ran dry while playing (a crackle each), since the last call
unsigned mSDLAudioTakeGaps(void);
// mGBA-Link: for how many ms the sound card took nothing (the game went on without sound)
unsigned mSDLAudioTakeSilent(void);

// mGBA-Link: shortens sound at the same pitch (fast forward): `in` (stereo) goes in, up to
// `outFrames` come out, how many is returned; `restart`: begin anew. Called by the sound thread.
// `state`: one per device, NULL at first; outFrames 0: given back.
typedef int (*mSDLAudioStretcher)(void** state, const int16_t* in, int inFrames, int16_t* out, int outFrames, int rate, bool restart);
void mSDLAudioSetStretcher(mSDLAudioStretcher);
bool mSDLAudioCanStretch(void);

// mGBA-Link (Windows): DirectSound instead of WASAPI; takes effect with the next mSDLInitAudio
void mSDLAudioPreferDirectSound(bool);
uint64_t mSDLAudioTakeConsumed(int* rate, unsigned* calls);
const char* mSDLAudioDriverInfo(void);
unsigned mSDLAudioTakeClicks(int* biggest);
bool mSDLAudioClickSnapshot(int16_t* out, size_t frames, unsigned* rate);

CXX_GUARD_END

#endif
