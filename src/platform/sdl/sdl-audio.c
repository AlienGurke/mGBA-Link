/* Copyright (c) 2013-2015 Jeffrey Pfau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include "sdl-audio.h"

#include <math.h>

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

// mGBA-Link: 4th-order Butterworth low-pass (two biquads), per channel; only touched in the
// sound callback apart from the wanted cutoff
static int _lowPassHz;
struct _Biquad {
	float b0, b1, b2, a1, a2;
};
static struct _Biquad _lp[2];
static float _lpState[2][2][2]; // [channel][stage][z1, z2]
static int _lpHz, _lpRate;

void mSDLAudioSetLowPass(int hz) {
	__atomic_store_n(&_lowPassHz, hz, __ATOMIC_RELAXED);
}

static void _lowPassSetup(int hz, int rate) {
	static const float q[2] = { 0.5411961f, 1.3065630f };
	const float w0 = 2.0f * 3.14159265f * (float) hz / (float) rate;
	const float c = cosf(w0);
	int i;
	for (i = 0; i < 2; ++i) {
		const float alpha = sinf(w0) / (2.0f * q[i]);
		const float a0 = 1.0f + alpha;
		_lp[i].b0 = (1.0f - c) / 2.0f / a0;
		_lp[i].b1 = (1.0f - c) / a0;
		_lp[i].b2 = (1.0f - c) / 2.0f / a0;
		_lp[i].a1 = -2.0f * c / a0;
		_lp[i].a2 = (1.0f - alpha) / a0;
	}
	memset(_lpState, 0, sizeof(_lpState));
	_lpHz = hz;
	_lpRate = rate;
}

static void _lowPass(short* data, int frames, int channels, int rate) {
	int hz = __atomic_load_n(&_lowPassHz, __ATOMIC_RELAXED);
	if (hz <= 0 || hz * 2 >= rate || channels < 1 || channels > 2) {
		return;
	}
	if (hz != _lpHz || rate != _lpRate) {
		_lowPassSetup(hz, rate);
	}
	int f, ch, st;
	for (f = 0; f < frames; ++f) {
		for (ch = 0; ch < channels; ++ch) {
			float x = data[f * channels + ch];
			for (st = 0; st < 2; ++st) {
				const struct _Biquad* b = &_lp[st];
				float* z = _lpState[ch][st];
				const float y = b->b0 * x + z[0];
				z[0] = b->b1 * x - b->a1 * y + z[1];
				z[1] = b->b2 * x - b->a2 * y;
				x = y;
			}
			if (x > 32767.0f) {
				x = 32767.0f;
			} else if (x < -32768.0f) {
				x = -32768.0f;
			}
			data[f * channels + ch] = (short) lrintf(x);
		}
	}
}

bool mSDLInitAudio(struct mSDLAudio* context, struct mCoreThread* threadContext) {
#if defined(_WIN32) && SDL_VERSION_ATLEAST(2, 0, 8)
	if (!getenv("SDL_AUDIODRIVER")) {
		_putenv_s("SDL_AUDIODRIVER", "directsound");
	}
#endif
	if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) {
		mLOG(SDL_AUDIO, ERROR, "Could not initialize SDL sound system: %s", SDL_GetError());
		return false;
	}

	context->desiredSpec.freq = context->sampleRate;
	context->desiredSpec.format = AUDIO_S16SYS;
	context->desiredSpec.channels = 2;
	context->desiredSpec.samples = context->samples;
	context->desiredSpec.callback = _mSDLAudioCallback;
	context->desiredSpec.userdata = context;

#if SDL_VERSION_ATLEAST(2, 0, 0)
	context->deviceId = SDL_OpenAudioDevice(0, 0, &context->desiredSpec, &context->obtainedSpec, SDL_AUDIO_ALLOW_FREQUENCY_CHANGE);
	if (context->deviceId == 0) {
#else
	if (SDL_OpenAudio(&context->desiredSpec, &context->obtainedSpec) < 0) {
#endif
		mLOG(SDL_AUDIO, ERROR, "Could not open SDL sound system");
		return false;
	}
	context->core = 0;

	if (threadContext) {
		context->core = threadContext->core;
		context->sync = &threadContext->impl->sync;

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
		memset(((short*) data) + audioContext->obtainedSpec.channels * available, 0, (len - available) * audioContext->obtainedSpec.channels * sizeof(short));
	}
	_lowPass((short*) data, len, audioContext->obtainedSpec.channels, audioContext->obtainedSpec.freq);
}
