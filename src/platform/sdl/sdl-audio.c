/* Copyright (c) 2013-2015 Jeffrey Pfau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include "sdl-audio.h"

#include <stdio.h>

#include <mgba/core/core.h>
#include <mgba/core/thread.h>
#include <mgba/internal/gba/audio.h>
#include <mgba/internal/gba/gba.h>

#include <mgba/core/blip_buf.h>

#define BUFFER_SIZE (GBA_AUDIO_SAMPLES >> 2)

mLOG_DEFINE_CATEGORY(SDL_AUDIO, "SDL Audio", "platform.sdl.audio");

static void _mSDLAudioCallback(void* context, Uint8* data, int len);

// mGBA-Link: the sound ran dry (the callback found less than it needed after a full one)
static unsigned _gaps;
static bool _lastFull;

unsigned mSDLAudioTakeGaps(void) {
	return __atomic_exchange_n(&_gaps, 0, __ATOMIC_RELAXED);
}

// mGBA-Link: how many samples the sound card took (for the log: does it take them at its rate?)
static uint64_t _consumed;
static int _deviceRate;
static unsigned _calls;
static char _driverInfo[96];

// mGBA-Link: a click check on what goes to the sound card, and the last 16 s of it, so a click
// can be saved as a WAV for a closer look (Debug folder)
#define CLICK_RING (48000 * 16)
static int16_t _clickRing[CLICK_RING][2];
static uint64_t _ringPos;        // frames written so far
static uint64_t _clickAt;        // the frame of a click not saved yet (0: none)
static unsigned _clickCount;
static int _clickMax;
static float _d2avg[2];
static int _hist[2][2];

static void _clickCheck(const short* out, int frames, int ch) {
	int i;
	for (i = 0; i < frames; ++i) {
		int c;
		for (c = 0; c < 2; ++c) {
			int x = out[i * ch + (ch == 2 ? c : 0)];
			int d2 = x - 2 * _hist[c][1] + _hist[c][0];
			if (d2 < 0) {
				d2 = -d2;
			}
			// a jump far bigger than the music around it right now
			if (d2 > 600 && d2 > 12.f * _d2avg[c] + 200) {
				++_clickCount;
				if (d2 > _clickMax) {
					_clickMax = d2;
				}
				if (!_clickAt) {
					_clickAt = _ringPos + 1;
				}
			}
			_d2avg[c] += (d2 - _d2avg[c]) * 0.002f;
			_hist[c][0] = _hist[c][1];
			_hist[c][1] = x;
			_clickRing[_ringPos % CLICK_RING][c] = (int16_t) x;
		}
		++_ringPos;
	}
}

unsigned mSDLAudioTakeClicks(int* biggest) {
	if (biggest) {
		*biggest = __atomic_exchange_n(&_clickMax, 0, __ATOMIC_RELAXED);
	}
	return __atomic_exchange_n(&_clickCount, 0, __ATOMIC_RELAXED);
}

// 2 s around the first click not saved yet (1 s before, 1 s after), once that second is there
bool mSDLAudioClickSnapshot(int16_t* out, size_t frames, unsigned* rate) {
	uint64_t at = __atomic_load_n(&_clickAt, __ATOMIC_ACQUIRE);
	uint64_t pos = __atomic_load_n(&_ringPos, __ATOMIC_ACQUIRE);
	if (!at || frames > CLICK_RING / 2 || pos < at + frames / 2) {
		return false;
	}
	if (pos - (at - 1) > CLICK_RING - frames) {
		// too old already
		__atomic_store_n(&_clickAt, 0, __ATOMIC_RELEASE);
		return false;
	}
	uint64_t start = at - 1 >= frames / 2 ? at - 1 - frames / 2 : 0;
	size_t i;
	for (i = 0; i < frames; ++i) {
		out[i * 2] = _clickRing[(start + i) % CLICK_RING][0];
		out[i * 2 + 1] = _clickRing[(start + i) % CLICK_RING][1];
	}
	if (rate) {
		*rate = (unsigned) _deviceRate;
	}
	__atomic_store_n(&_clickAt, 0, __ATOMIC_RELEASE);
	return true;
}
const char* mSDLAudioDriverInfo(void) {
	return _driverInfo;
}
uint64_t mSDLAudioTakeConsumed(int* rate, unsigned* calls) {
	if (rate) {
		*rate = _deviceRate;
	}
	if (calls) {
		*calls = __atomic_exchange_n(&_calls, 0, __ATOMIC_RELAXED);
	}
	return __atomic_exchange_n(&_consumed, 0, __ATOMIC_RELAXED);
}

bool mSDLInitAudio(struct mSDLAudio* context, struct mCoreThread* threadContext) {
#if defined(_WIN32) && SDL_VERSION_ATLEAST(2, 0, 8)
	// mGBA-Link: WASAPI (Windows' own sound system, woken by the sound card for every piece)
	// instead of DirectSound. SDL's DirectSound output looks every 1 ms where the write position
	// is and fills the piece after it, without noting which one it filled last; when the
	// position moved past two piece borders between two looks, one piece kept its sound from
	// 85 ms before (constant crackle) and the card got only ~45100 instead of 48000 samples a
	// second, so the emulation slowed to 56 frames/s (log 21.12. 00:21). WASAPI is woken by the
	// sound card for every piece and never plays old sound again.
	// DirectSound stays as the fallback if WASAPI does not open.
	static int ownDriverState = -1;   // -1 not decided, 0 the user set SDL_AUDIODRIVER, 1 ours
	static bool wasapiFailed = false;
	if (ownDriverState < 0) {
		ownDriverState = getenv("SDL_AUDIODRIVER") ? 0 : 1;
	}
	bool ownDriver = ownDriverState == 1 && !wasapiFailed;
	if (ownDriverState == 1) {
		_putenv_s("SDL_AUDIODRIVER", wasapiFailed ? "directsound" : "wasapi,directsound");
	}
#endif
	if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) {
#if defined(_WIN32) && SDL_VERSION_ATLEAST(2, 0, 8)
		if (ownDriver) {
			wasapiFailed = true;
			_putenv_s("SDL_AUDIODRIVER", "directsound");
			if (!getenv("SDL_AUDIO_DEVICE_SAMPLE_FRAMES")) {
				// (DirectSound: bigger pieces, so a big step of the play position skips none)
				_putenv_s("SDL_AUDIO_DEVICE_SAMPLE_FRAMES", "1024");
			}
			if (SDL_InitSubSystem(SDL_INIT_AUDIO) >= 0) {
				goto audioReady;
			}
		}
#endif
		mLOG(SDL_AUDIO, ERROR, "Could not initialize SDL sound system: %s", SDL_GetError());
		return false;
	}
#if defined(_WIN32) && SDL_VERSION_ATLEAST(2, 0, 8)
audioReady:
#endif

	context->desiredSpec.freq = context->sampleRate;
	context->desiredSpec.format = AUDIO_S16SYS;
	context->desiredSpec.channels = 2;
	context->desiredSpec.samples = context->samples;
	context->desiredSpec.callback = _mSDLAudioCallback;
	context->desiredSpec.userdata = context;

#if SDL_VERSION_ATLEAST(2, 0, 0)
	context->deviceId = SDL_OpenAudioDevice(0, 0, &context->desiredSpec, &context->obtainedSpec, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
#if defined(_WIN32) && SDL_VERSION_ATLEAST(2, 0, 8)
	if (context->deviceId == 0 && ownDriver) {
		// WASAPI did not open the device: DirectSound as before
		SDL_QuitSubSystem(SDL_INIT_AUDIO);
		wasapiFailed = true;
		_putenv_s("SDL_AUDIODRIVER", "directsound");
		if (!getenv("SDL_AUDIO_DEVICE_SAMPLE_FRAMES")) {
			_putenv_s("SDL_AUDIO_DEVICE_SAMPLE_FRAMES", "1024");
		}
		if (SDL_InitSubSystem(SDL_INIT_AUDIO) >= 0) {
			context->deviceId = SDL_OpenAudioDevice(0, 0, &context->desiredSpec, &context->obtainedSpec, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
		}
	}
#endif
	if (context->deviceId == 0) {
#else
	if (SDL_OpenAudio(&context->desiredSpec, &context->obtainedSpec) < 0) {
#endif
		mLOG(SDL_AUDIO, ERROR, "Could not open SDL sound system");
		return false;
	}
#if SDL_VERSION_ATLEAST(2, 0, 0)
	{
		const char* drv = SDL_GetCurrentAudioDriver();
		snprintf(_driverInfo, sizeof(_driverInfo), "output %s", drv ? drv : "?");
	}
#endif
	context->core = 0;

	if (threadContext) {
		context->core = threadContext->core;
		context->sync = &threadContext->impl->sync;

		// mGBA-Link: the sound rates right away, not only in the first callback - before, what the
		// game made until then was made for 96000 Hz and played at 48000 (a glitch at the start)
		if (context->core && context->sync) {
			double faux = context->sync->fpsTarget > 0 ? GBAAudioCalculateRatio(1, context->sync->fpsTarget, 1) : 1;
			int32_t clk = context->core->frequency(context->core);
			blip_t* l = context->core->getAudioChannel(context->core, 0);
			blip_t* r = context->core->getAudioChannel(context->core, 1);
			mCoreSyncLockAudio(context->sync);
			if (l) {
				blip_set_rates(l, clk, context->obtainedSpec.freq * faux);
			}
			if (r) {
				blip_set_rates(r, clk, context->obtainedSpec.freq * faux);
			}
			mCoreSyncUnlockAudio(context->sync);
		}
#if SDL_VERSION_ATLEAST(2, 0, 0)
		SDL_PauseAudioDevice(context->deviceId, 0);
#else
		SDL_PauseAudio(0);
#endif
	}

	return true;
}

void mSDLDeinitAudio(struct mSDLAudio* context) {
	UNUSED(context);
#if SDL_VERSION_ATLEAST(2, 0, 0)
	SDL_PauseAudioDevice(context->deviceId, 1);
	SDL_CloseAudioDevice(context->deviceId);
#else
	SDL_PauseAudio(1);
	SDL_CloseAudio();
#endif
	SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

void mSDLPauseAudio(struct mSDLAudio* context) {
#if SDL_VERSION_ATLEAST(2, 0, 0)
	SDL_PauseAudioDevice(context->deviceId, 1);
#else
	UNUSED(context);
	SDL_PauseAudio(1);
#endif
}

void mSDLResumeAudio(struct mSDLAudio* context) {
#if SDL_VERSION_ATLEAST(2, 0, 0)
	SDL_PauseAudioDevice(context->deviceId, 0);
#else
	UNUSED(context);
	SDL_PauseAudio(0);
#endif
}

static void _mSDLAudioCallback(void* context, Uint8* data, int len) {
	struct mSDLAudio* audioContext = context;
	if (!context || !audioContext->core) {
		memset(data, 0, len);
		return;
	}
	blip_t* left = NULL;
	blip_t* right = NULL;
	int32_t clockRate = GBA_ARM7TDMI_FREQUENCY;
	if (audioContext->core) {
		left = audioContext->core->getAudioChannel(audioContext->core, 0);
		right = audioContext->core->getAudioChannel(audioContext->core, 1);
		clockRate = audioContext->core->frequency(audioContext->core);
	}
	double fauxClock = 1;
	if (audioContext->sync) {
		if (audioContext->sync->fpsTarget > 0) {
			fauxClock = GBAAudioCalculateRatio(1, audioContext->sync->fpsTarget, 1);
		}
		mCoreSyncLockAudio(audioContext->sync);
	}
	blip_set_rates(left, clockRate, audioContext->obtainedSpec.freq * fauxClock);
	blip_set_rates(right, clockRate, audioContext->obtainedSpec.freq * fauxClock);
	len /= 2 * audioContext->obtainedSpec.channels;
	_deviceRate = audioContext->obtainedSpec.freq;
	__atomic_fetch_add(&_consumed, (uint64_t) len, __ATOMIC_RELAXED);
	__atomic_fetch_add(&_calls, 1, __ATOMIC_RELAXED);
	int available = blip_samples_avail(left);
	if (available > len) {
		available = len;
	}
	blip_read_samples(left, (short*) data, available, audioContext->obtainedSpec.channels == 2);
	if (audioContext->obtainedSpec.channels == 2) {
		blip_read_samples(right, ((short*) data) + 1, available, 1);
	}

	if (audioContext->sync) {
		mCoreSyncConsumeAudio(audioContext->sync);
	}
	if (available < len && _lastFull) {
		__atomic_fetch_add(&_gaps, 1, __ATOMIC_RELAXED);
	}
	_lastFull = available >= len;
	if (available < len) {
		// mGBA-Link: too little sound - fade the last value out instead of a jump to 0 (a click)
		short* out = (short*) data;
		int ch = audioContext->obtainedSpec.channels;
		int l = available ? out[(available - 1) * ch] : 0;
		int r = (available && ch == 2) ? out[(available - 1) * ch + 1] : 0;
		int n = len - available;
		int i;
		for (i = 0; i < n; ++i) {
			int k = n - 1 - i;
			out[(available + i) * ch] = (short) (l * k / n);
			if (ch == 2) {
				out[(available + i) * ch + 1] = (short) (r * k / n);
			}
		}
	}
	_clickCheck((const short*) data, len, audioContext->obtainedSpec.channels);
}
