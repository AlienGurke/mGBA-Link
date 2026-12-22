/* Copyright (c) 2013-2015 Jeffrey Pfau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include "sdl-audio.h"

#include <stdlib.h>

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

static mSDLAudioStretcher _stretcher;
static int _devices;   // open ones
static bool _preferDirectSound;

void mSDLAudioSetStretcher(mSDLAudioStretcher stretcher) {
	_stretcher = stretcher;
}

bool mSDLAudioCanStretch(void) {
	return _stretcher && __atomic_load_n(&_devices, __ATOMIC_ACQUIRE) > 0;
}

void mSDLAudioPreferDirectSound(bool prefer) {
	_preferDirectSound = prefer;
}

// the frames per second the sound is made for
static float _soundFps(const struct mCoreSync* sync) {
	return sync->audioStretch > 1 && sync->audioFps > 0 ? sync->audioFps : sync->fpsTarget;
}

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
	static bool ownFrames = false;    // SDL_AUDIO_DEVICE_SAMPLE_FRAMES is not the user's
	if (ownDriverState < 0) {
		ownDriverState = getenv("SDL_AUDIODRIVER") ? 0 : 1;
		ownFrames = !getenv("SDL_AUDIO_DEVICE_SAMPLE_FRAMES");
	}
	// (chosen in the menu: 3DS Link > Picture and sound on the PC > Sound output)
	bool directSound = wasapiFailed || _preferDirectSound;
	bool ownDriver = ownDriverState == 1 && !directSound;
	if (ownDriverState == 1) {
		_putenv_s("SDL_AUDIODRIVER", directSound ? "directsound" : "wasapi,directsound");
		if (ownFrames) {
			// (DirectSound: bigger pieces, so a big step of the play position skips none; an
			// empty value removes it)
			_putenv_s("SDL_AUDIO_DEVICE_SAMPLE_FRAMES", directSound ? "1024" : "");
		}
	}
#endif
	if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) {
#if defined(_WIN32) && SDL_VERSION_ATLEAST(2, 0, 8)
		if (ownDriver) {
			wasapiFailed = true;
			_putenv_s("SDL_AUDIODRIVER", "directsound");
			if (ownFrames) {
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
		if (ownFrames) {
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
			double faux = _soundFps(context->sync) > 0 ? GBAAudioCalculateRatio(1, _soundFps(context->sync), 1) : 1;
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
	if (!context->counted) {
		context->counted = true;
		__atomic_fetch_add(&_devices, 1, __ATOMIC_RELEASE);
	}

	return true;
}

void mSDLDeinitAudio(struct mSDLAudio* context) {
	if (context->counted) {
		context->counted = false;
		__atomic_fetch_sub(&_devices, 1, __ATOMIC_RELEASE);
	}
#if SDL_VERSION_ATLEAST(2, 0, 0)
	SDL_PauseAudioDevice(context->deviceId, 1);
	SDL_CloseAudioDevice(context->deviceId);
#else
	SDL_PauseAudio(1);
	SDL_CloseAudio();
#endif
	SDL_QuitSubSystem(SDL_INIT_AUDIO);
	// (the sound thread is gone now)
	if (context->stretcher && _stretcher) {
		_stretcher(&context->stretcher, NULL, 0, NULL, 0, 0, false);
	}
	free(context->stretchIn);
	context->stretchIn = NULL;
	context->stretching = false;
	context->smooth = false;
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

// too little sound: the last value fades out instead of a jump to 0 (a click)
static void _fadeRest(short* out, int available, int len, int ch) {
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

// fast forward: the sound was made at normal speed, so there is several times too much of it -
// all of it goes through the stretcher, which plays it faster at the same pitch
#define STRETCH_IN 0x4000

static void _smoothStart(const short* last, short* out, int len) {
	int n = len < 128 ? len : 128;
	int dl = last[0] - out[0];
	int dr = last[1] - out[1];
	int i;
	for (i = 0; i < n; ++i) {
		int l = out[i * 2] + dl * (n - i) / n;
		int r = out[i * 2 + 1] + dr * (n - i) / n;
		out[i * 2] = l > 32767 ? 32767 : l < -32768 ? -32768 : l;
		out[i * 2 + 1] = r > 32767 ? 32767 : r < -32768 ? -32768 : r;
	}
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
		mCoreSyncLockAudio(audioContext->sync);
		float fps = _soundFps(audioContext->sync);
		if (fps > 0) {
			fauxClock = GBAAudioCalculateRatio(1, fps, 1);
		}
	}
	blip_set_rates(left, clockRate, audioContext->obtainedSpec.freq * fauxClock);
	blip_set_rates(right, clockRate, audioContext->obtainedSpec.freq * fauxClock);
	len /= 2 * audioContext->obtainedSpec.channels;
	_deviceRate = audioContext->obtainedSpec.freq;
	__atomic_fetch_add(&_consumed, (uint64_t) len, __ATOMIC_RELAXED);
	__atomic_fetch_add(&_calls, 1, __ATOMIC_RELAXED);
	int available = blip_samples_avail(left);
	if (audioContext->sync && audioContext->sync->audioStretch > 1 && _stretcher && audioContext->obtainedSpec.channels == 2 &&
	    (audioContext->stretchIn || (audioContext->stretchIn = malloc(STRETCH_IN * 2 * sizeof(int16_t))))) {
		if (available > STRETCH_IN) {
			available = STRETCH_IN;
		}
		if (audioContext->sync->audioWait) {
			// a set speed: only what is played in this time at that speed. The emulation waits
			// for the rest to be taken (all of it taken each time: up to 8 times as fast)
			audioContext->stretchDue += len * audioContext->sync->audioStretch;
			int take = (int) audioContext->stretchDue;
			if (available > take) {
				available = take;
			}
			audioContext->stretchDue -= available;
			if (audioContext->stretchDue > len) {
				audioContext->stretchDue = len;   // (the PC is too slow: not made up for later)
			}
		}
		blip_read_samples(left, audioContext->stretchIn, available, 1);
		blip_read_samples(right, audioContext->stretchIn + 1, available, 1);
		mCoreSyncConsumeAudio(audioContext->sync);
		short* out = (short*) data;
		int got = _stretcher(&audioContext->stretcher, audioContext->stretchIn, available, out, len, audioContext->obtainedSpec.freq, !audioContext->stretching);
		if (got > 0 && (!audioContext->stretching || audioContext->smooth)) {
			_smoothStart(audioContext->lastOut, out, got);
		}
		if (got <= 0 && !audioContext->stretching) {
			// (the stretcher needs some sound first: the last value fades out meanwhile)
			int i;
			for (i = 0; i < len; ++i) {
				out[i * 2] = audioContext->lastOut[0] * (len - 1 - i) / len;
				out[i * 2 + 1] = audioContext->lastOut[1] * (len - 1 - i) / len;
			}
		} else if (got < len) {
			_fadeRest(out, got > 0 ? got : 0, len, 2);
		}
		audioContext->smooth = got < len;
		audioContext->stretching = true;
		audioContext->lastOut[0] = out[(len - 1) * 2];
		audioContext->lastOut[1] = out[(len - 1) * 2 + 1];
		_lastFull = false;   // (not counted as running dry)
		return;
	}
	audioContext->stretchDue = 0;
	if (audioContext->stretching && audioContext->stretchIn) {
		// back to normal speed: what was held for fast forward is left out - the emulation would
		// stand still until all of it has been played
		int keep = (int) audioContext->samples > len ? (int) audioContext->samples : len;
		int extra = available - keep;
		if (extra > STRETCH_IN) {
			extra = STRETCH_IN;
		}
		if (extra > 0) {
			blip_read_samples(left, audioContext->stretchIn, extra, 1);
			blip_read_samples(right, audioContext->stretchIn + 1, extra, 1);
			available -= extra;
		}
	}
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
		_fadeRest((short*) data, available, len, audioContext->obtainedSpec.channels);
	}
	if (audioContext->obtainedSpec.channels == 2 && len > 0) {
		short* out = (short*) data;
		if (audioContext->stretching && available > 0) {
			// back to normal speed: the sound goes on somewhere else, without a click
			_smoothStart(audioContext->lastOut, out, available);
			audioContext->stretching = false;
			audioContext->smooth = false;
		}
		audioContext->lastOut[0] = out[(len - 1) * 2];
		audioContext->lastOut[1] = out[(len - 1) * 2 + 1];
	}
	_clickCheck((const short*) data, len, audioContext->obtainedSpec.channels);
}
