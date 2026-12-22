/* Copyright (c) 2013-2017 Jeffrey Pfau
 * HQ sound for MP2K games: mGBA-Link (2026)
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include <mgba/internal/gba/extra/audio-mixer.h>

#include <mgba/internal/arm/arm.h>
#include <mgba/internal/gba/gba.h>
#include <mgba/internal/gba/memory.h>
#include <mgba/internal/gba/video.h>

#include <math.h>

/* How it works
 *
 * Most GBA games play their music with Nintendo's MP2K engine ("m4a", "Sappy"). Once a frame
 * the game mixes up to 12 instruments (8-bit samples) into one 8-bit buffer at a low rate
 * (Pokemon: 13379 Hz), which DMA plays through the DirectSound FIFOs. Rounding everything to
 * 8 bit - also quiet instruments - and holding each value for a whole step is the hiss and
 * crackle of GBA music.
 *
 * Here the game keeps running exactly as it does (its own mix included, so nothing about the
 * game changes), but what comes out of the FIFOs is replaced: once a frame we look at the
 * engine's channels (which instrument, how fast, how loud - the volumes the game itself just
 * worked out) and mix the same instruments again in floating point at the output rate, with
 * cubic interpolation between their samples, and the engine's reverb. The PSG channels
 * (square waves, noise) are not touched.
 *
 * Compressed (Game Freak DPCM, the Pokémon cries) and reversed samples are played as the
 * engine plays them. Anything this does not know (another instrument type, a changed engine)
 * switches it off for the game: then the game's own sound plays, as without HQ sound. */

static bool _hqEnabled = false;

void GBAAudioMixerSetHQ(bool enabled) {
	__atomic_store_n(&_hqEnabled, enabled, __ATOMIC_RELAXED);
}

bool GBAAudioMixerHQ(void) {
	return __atomic_load_n(&_hqEnabled, __ATOMIC_RELAXED);
}

// the parts of the engine's SoundInfo and SoundChannel we need (offsets in the game's memory)
enum {
	HQ_SI_MAGIC = 0x00,
	HQ_SI_REVERB = 0x05,
	HQ_SI_MAX_CHANS = 0x06,
	HQ_SI_DMA_PERIOD = 0x0B,
	HQ_SI_SAMPLES_PER_VBLANK = 0x10,
	HQ_SI_PCM_FREQ = 0x14,
	HQ_SI_CHANNELS = 0x50,
	HQ_SC_SIZE = 0x40,
	HQ_SC_STATUS = 0x00,
	HQ_SC_TYPE = 0x01,
	HQ_SC_ENV_RIGHT = 0x0A,
	HQ_SC_ENV_LEFT = 0x0B,
	HQ_SC_FREQUENCY = 0x20,
	HQ_SC_WAVE = 0x24,
	HQ_SC_CURRENT = 0x28,
	HQ_SF_ON = 0xC7,
	HQ_TYPE_FIXED = 0x08,
	HQ_TYPE_REVERSE = 0x10,
	HQ_TYPE_COMPRESSED = 0x20,
};

// Game Freak's DPCM (the engine's gDeltaEncodingTable): 64 samples in 33 bytes - the first
// sample as it is, then 63 steps of 4 bits (the second byte's low half, then high/low halves)
static const int8_t _dpcmDelta[16] = { 0, 1, 4, 9, 16, 25, 36, 49, -64, -49, -36, -25, -16, -9, -4, -1 };

static void _mp2kInit(void* cpu, struct mCPUComponent* component);
static void _mp2kDeinit(struct mCPUComponent* component);
static bool _mp2kEngage(struct GBAAudioMixer* mixer, uint32_t address);
static void _mp2kVblank(struct GBAAudioMixer* mixer);
static void _mp2kStep(struct GBAAudioMixer* mixer);

void GBAAudioMixerCreate(struct GBAAudioMixer* mixer) {
	mixer->d.init = _mp2kInit;
	mixer->d.deinit = _mp2kDeinit;
	mixer->engage = _mp2kEngage;
	mixer->vblank = _mp2kVblank;
	mixer->step = _mp2kStep;
}

static void _reset(struct GBAAudioMixer* mixer) {
	memset(mixer->hq, 0, sizeof(mixer->hq));
	memset(mixer->tail, 0, sizeof(mixer->tail));
	memset(mixer->history, 0, sizeof(mixer->history));
	memset(mixer->historyLength, 0, sizeof(mixer->historyLength));
	memset(mixer->out, 0, sizeof(mixer->out));   // (the reverb looks back into it)
	mixer->frame = 0;
	mixer->segmentFraction = 0;
	mixer->outWrite = 0;
	mixer->outRead = 0;
	mixer->outA = 0;
	mixer->outB = 0;
}

void GBAAudioMixerResync(struct GBAAudioMixer* mixer) {
	_reset(mixer);
}

static void _mp2kInit(void* cpu, struct mCPUComponent* component) {
	struct ARMCore* arm = cpu;
	struct GBA* gba = (struct GBA*) arm->master;
	struct GBAAudioMixer* mixer = (struct GBAAudioMixer*) component;
	gba->audio.mixer = mixer;
	mixer->p = &gba->audio;
	mixer->contextAddress = 0;
	mixer->fifoHalf[0] = 0;
	mixer->fifoHalf[1] = 1;
	mixer->fifoMp2k[0] = false;
	mixer->fifoMp2k[1] = false;
	mixer->underflows = 0;
	mixer->offWhy = NULL;
	memset(mixer->psgVol, 0, sizeof(mixer->psgVol));
	mixer->unsupported = false;
	mixer->active = false;
	_reset(mixer);
}

static void _mp2kDeinit(struct mCPUComponent* component) {
	UNUSED(component);
}

static bool _mp2kEngage(struct GBAAudioMixer* mixer, uint32_t address) {
	if (address != mixer->contextAddress) {
		mixer->contextAddress = address;
		mixer->unsupported = false;
		mixer->offWhy = NULL;
		_reset(mixer);
	}
	return true;
}

// the game's memory as a pointer (ROM, EWRAM, IWRAM), or NULL if [address, +length) is not in it
static const uint8_t* _host(struct GBA* gba, uint32_t address, uint32_t length) {
	const struct GBAMemory* memory = &gba->memory;
	if (length > 0x2000000) {
		return NULL;
	}
	switch (address >> 24) {
	case REGION_CART0:
	case REGION_CART0_EX:
	case REGION_CART1:
	case REGION_CART1_EX:
	case REGION_CART2:
	case REGION_CART2_EX: {
		uint32_t offset = address & 0x01FFFFFF;
		if (!memory->rom || (uint64_t) offset + length > memory->romSize) {
			return NULL;
		}
		return (const uint8_t*) memory->rom + offset;
	}
	case REGION_WORKING_RAM: {
		uint32_t offset = address & 0x00FFFFFF;
		if ((uint64_t) offset + length > SIZE_WORKING_RAM) {
			return NULL;
		}
		return (const uint8_t*) memory->wram + offset;
	}
	case REGION_WORKING_IRAM: {
		uint32_t offset = address & 0x00FFFFFF;
		if ((uint64_t) offset + length > SIZE_WORKING_IRAM) {
			return NULL;
		}
		return (const uint8_t*) memory->iwram + offset;
	}
	default:
		return NULL;
	}
}

static uint32_t _u32(const uint8_t* p) {
	return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t) p[3] << 24);
}

// gives up on HQ sound for this game (its own sound plays from now on)
static void _unsupported(struct GBAAudioMixer* mixer, const char* why, uint32_t value) {
	if (!mixer->unsupported) {
		mLOG(GBA_AUDIO, INFO, "HQ sound off for this game: %s (0x%08X)", why, value);
		mixer->offWhy = why;
		mixer->offValue = value;
	}
	mixer->unsupported = true;
	mixer->active = false;
	mixer->p->externalMixing = false;
}

// looks at the engine's channels (once a frame, after the game's sound code ran)
// 1: looked; 0: the game is just in its sound code (the last state again); -1: the engine is
// stopped or not set up (m4aSoundVSyncOff, after a reset) or something unknown
static int _update(struct GBAAudioMixer* mixer, int* reverb, int* period) {
	struct GBA* gba = mixer->p->p;
	const uint8_t* info = _host(gba, mixer->contextAddress, HQ_SI_CHANNELS + HQ_SC_SIZE * MP2K_MAX_SOUND_CHANNELS);
	if (!info) {
		_unsupported(mixer, "sound info not in memory", mixer->contextAddress);
		return -1;
	}
	uint32_t magic = _u32(info + HQ_SI_MAGIC);
	if (magic != MP2K_MAGIC) {
		// in its sound code right now: the last state again; anything else: stopped
		return magic - MP2K_MAGIC <= 8 ? 0 : -1;
	}
	int32_t pcmFreq = (int32_t) _u32(info + HQ_SI_PCM_FREQ);
	int32_t perVblank = (int32_t) _u32(info + HQ_SI_SAMPLES_PER_VBLANK);
	int maxChans = info[HQ_SI_MAX_CHANS];
	if (pcmFreq < 4000 || pcmFreq > 50000 || perVblank < 50 || perVblank > 1000 || maxChans > MP2K_MAX_SOUND_CHANNELS) {
		_unsupported(mixer, "unknown engine settings", (uint32_t) pcmFreq);
		return -1;
	}
	*reverb = info[HQ_SI_REVERB];
	*period = info[HQ_SI_DMA_PERIOD];

	int i;
	for (i = 0; i < MP2K_MAX_SOUND_CHANNELS; ++i) {
		struct GBAAudioHQChannel* ch = &mixer->hq[i];
		const uint8_t* sc = info + HQ_SI_CHANNELS + HQ_SC_SIZE * i;
		uint8_t status = i < maxChans ? sc[HQ_SC_STATUS] : 0;
		if (!(status & HQ_SF_ON)) {
			// stopped by the game: a non-looping sample that ran out plays to its end, else
			// it fades out within this frame (no click)
			if (ch->playing && !ch->stopping) {
				ch->stopping = true;
			}
			ch->seen = false;
			continue;
		}
		uint8_t type = sc[HQ_SC_TYPE];
		if (type & ~(HQ_TYPE_FIXED | HQ_TYPE_REVERSE | HQ_TYPE_COMPRESSED)) {
			_unsupported(mixer, "instrument type", type);
			return -1;
		}
		// reversed / compressed: the engine keeps its position differently there (an index,
		// counted from the end) - such notes are followed by their start only
		const bool special = (type & (HQ_TYPE_REVERSE | HQ_TYPE_COMPRESSED)) != 0;
		uint32_t wave = _u32(sc + HQ_SC_WAVE);
		uint32_t current = _u32(sc + HQ_SC_CURRENT);
		float volA = sc[HQ_SC_ENV_RIGHT] / 256.f;
		float volB = sc[HQ_SC_ENV_LEFT] / 256.f;
		double rate = type & HQ_TYPE_FIXED ? (double) pcmFreq : (double) _u32(sc + HQ_SC_FREQUENCY);
		const uint8_t* header = _host(gba, wave, 16);
		if (!header) {
			_unsupported(mixer, "wave header not in memory", wave);
			return -1;
		}
		uint32_t size = _u32(header + 12);
		const bool dpcm = (type & HQ_TYPE_COMPRESSED) && (header[0] | (header[1] << 8)) != 0;
		uint32_t gamePos = special ? 0 : current - (wave + 16);

		// a new note: another sample, or the game's position went back (not by a loop)
		bool fresh = !ch->playing || ch->stopping || !ch->seen || ch->wave != wave || ch->dpcm != dpcm ||
		             ch->reverse != ((type & HQ_TYPE_REVERSE) != 0);
		bool joined = !ch->playing && !ch->seen;   // not seen before: maybe long playing already
		uint32_t perFrame = (uint32_t) (rate * perVblank / pcmFreq) + 2;
		if (!fresh && !special) {
			if (gamePos < ch->gamePos) {
				// back: a loop (from near the end to the loop start), else started again
				bool wrapped = ch->loop && ch->gamePos + 2 * perFrame >= ch->size && gamePos >= ch->loopStart;
				fresh = !wrapped;
				if (fresh) {
					++mixer->events[2];
					int32_t* r = mixer->restartInfo[mixer->restartInfoCount++ & 3];
					r[0] = i;
					r[1] = (int32_t) ch->gamePos;
					r[2] = (int32_t) gamePos;
					r[3] = (int32_t) ch->size;
					r[4] = ch->loop ? (int32_t) ch->loopStart : -1;
				}
			} else if (gamePos - ch->gamePos > 3 * perFrame) {
				fresh = true;
				++mixer->events[3];
			}
		} else if (fresh) {
			++mixer->events[ch->playing && !ch->stopping && ch->seen ? 1 : 0];
		}
		if (fresh) {
			if (ch->playing && !ch->stopping && ch->volA + ch->volB > 0.004f) {
				++mixer->events[4];
				mixer->tail[i] = *ch;
				mixer->tail[i].fade = 1;   // (the length is set when rendering)
			}
			uint16_t waveStatus = header[2] | (header[3] << 8);
			const uint32_t bytes = dpcm ? (size + 63) / 64 * 33 : size;
			const uint8_t* data = _host(gba, wave + 16, bytes);
			if (!data || size == 0) {
				_unsupported(mixer, "wave data not in memory", wave);
				return -1;
			}
			ch->wave = wave;
			ch->data = (const int8_t*) data;
			ch->size = size;
			ch->loop = (waveStatus & 0xC000) != 0;
			ch->loopStart = _u32(header + 8);
			if (ch->loopStart >= size) {
				ch->loop = false;
			}
			ch->reverse = (type & HQ_TYPE_REVERSE) != 0;
			ch->dpcm = dpcm;
			ch->dpcmBlock = -1;
			if (ch->reverse) {
				ch->loop = false;   // (the engine does not loop reversed samples)
			}
			// a note started since the last look begins at its start; one that was already
			// playing when we started looking (HQ sound switched on, a state loaded) where the
			// game is
			ch->pos = !special && joined && gamePos > 2 * perFrame && gamePos < size ? gamePos : 0;
			ch->playing = true;
			ch->looped = false;
			ch->stopping = false;
			// starts at its volume right away (a ramp from 0 would soften drums)
			ch->volA = volA;
			ch->volB = volB;
		}
		if (fresh) {
			ch->rate = rate;
		}
		ch->gamePos = gamePos;
		ch->seen = true;
	}
	return 1;
}

static inline float _sample(struct GBAAudioHQChannel* ch, int32_t index) {
	if (ch->looped && index < (int32_t) ch->loopStart) {
		index += ch->size - ch->loopStart;   // (before the loop's start comes its end)
	}
	if (index < 0) {
		index = 0;
	}
	if ((uint32_t) index >= ch->size) {
		if (!ch->loop) {
			return 0.f;
		}
		uint32_t loopLength = ch->size - ch->loopStart;
		index = ch->loopStart + (int32_t) ((index - ch->loopStart) % loopLength);
	}
	if (ch->reverse) {
		index = (int32_t) ch->size - 1 - index;
	}
	if (!ch->dpcm) {
		return ch->data[index];
	}
	int32_t block = index >> 6;
	if (block != ch->dpcmBlock) {
		const uint8_t* b = (const uint8_t*) ch->data + block * 33;
		int8_t acc = (int8_t) b[0];
		ch->dpcmBuf[0] = acc;
		acc += _dpcmDelta[b[1] & 0xF];
		ch->dpcmBuf[1] = acc;
		int j, h;
		for (j = 2, h = 2; j < 64; j += 2, ++h) {
			acc += _dpcmDelta[b[h] >> 4];
			ch->dpcmBuf[j] = acc;
			acc += _dpcmDelta[b[h] & 0xF];
			ch->dpcmBuf[j + 1] = acc;
		}
		ch->dpcmBlock = block;
	}
	return ch->dpcmBuf[index & 63];
}

// the sample's value at pos for one output sample that covers step input samples: cubic
// (Catmull-Rom) between the samples when it moves by at most one per output sample; when it
// moves faster (a high note, a sample made at a high rate - hi-hats, cymbals) the mean of the
// input samples it passes - read only at single points, the samples it skips folded back as
// harsh noise, many one-sample spikes (log 21.12. 02:45)
static inline float _value(struct GBAAudioHQChannel* ch, double pos, double step) {
	int32_t index = (int32_t) pos;
	if (step <= 1.0) {
		float t = (float) (pos - index);
		float p0 = _sample(ch, index - 1);
		float p1 = _sample(ch, index);
		float p2 = _sample(ch, index + 1);
		float p3 = _sample(ch, index + 2);
		return p1 + 0.5f * t * (p2 - p0 + t * (2.f * p0 - 5.f * p1 + 4.f * p2 - p3 + t * (3.f * (p1 - p2) + p3 - p0)));
	}
	// the span [pos - step/2, pos + step/2) of the linear interpolation, in whole samples plus
	// the two partial ends
	double a = pos - step * 0.5, b = pos + step * 0.5;
	int32_t ia = (int32_t) floor(a), ib = (int32_t) floor(b);
	if (ib - ia > 64) {
		ib = ia + 64;
		b = ib;
	}
	double sum = 0;
	int32_t k;
	for (k = ia; k <= ib; ++k) {
		double lo = k > a ? k : a;
		double hi = k + 1 < b ? k + 1 : b;
		if (hi > lo) {
			sum += _sample(ch, k) * (hi - lo);
		}
	}
	return (float) (sum / (b - a));
}

// mixes one frame of output (length samples) into the newest history slot
static void _render(struct GBAAudioMixer* mixer, int length, int reverb, int period) {
	struct GBA* gba = mixer->p->p;
	mixer->frame = (mixer->frame + 1) % GBA_HQ_HISTORY;
	float (*out)[2] = mixer->history[mixer->frame];
	mixer->historyLength[mixer->frame] = length;

	// the engine's reverb: each new value starts as a quarter of four older ones - the same
	// place one and two buffer turns ago, both halves - times reverb/128
	if (reverb > 0 && period >= 2 && period < GBA_HQ_HISTORY) {
		// (in samples back from here, out of the ring of all that was mixed. Frame by frame the
		// frames are 1097 or 1098 samples long, and in every 4th one the last sample had no
		// reverb at all: 15 one-sample spikes a second)
		const double frameLength = (double) VIDEO_TOTAL_LENGTH / mixer->p->sampleInterval;
		uint32_t back[2] = { (uint32_t) (period * frameLength + 0.5), (uint32_t) ((period - 1) * frameLength + 0.5) };
		const float k = reverb / 512.f;
		int n;
		for (n = 0; n < 2; ++n) {
			if (back[n] < (uint32_t) length) {
				back[n] = length;   // (not mixed yet)
			}
			if (back[n] >= GBA_HQ_RING - GBA_HQ_MAX_SEGMENT) {
				back[n] = GBA_HQ_RING - GBA_HQ_MAX_SEGMENT;
			}
		}
		for (n = 0; n < length; ++n) {
			const float* a = mixer->out[(mixer->outWrite + n - back[0]) & (GBA_HQ_RING - 1)];
			const float* b = mixer->out[(mixer->outWrite + n - back[1]) & (GBA_HQ_RING - 1)];
			out[n][0] = out[n][1] = (a[0] + a[1] + b[0] + b[1]) * k;
		}
	} else {
		memset(out, 0, sizeof(float) * 2 * length);
	}

	const struct GBAAudio* audio = mixer->p;
	const double outRate = (double) GBA_ARM7TDMI_FREQUENCY / audio->sampleInterval;
	const uint8_t* info = _host(gba, mixer->contextAddress, HQ_SI_CHANNELS + HQ_SC_SIZE * MP2K_MAX_SOUND_CHANNELS);
	int32_t pcmFreq = info ? (int32_t) _u32(info + HQ_SI_PCM_FREQ) : 13379;
	int i;
	// replaced notes: on at their speed, fading out within ~3 ms
	for (i = 0; i < MP2K_MAX_SOUND_CHANNELS; ++i) {
		struct GBAAudioHQChannel* t = &mixer->tail[i];
		if (!t->fade) {
			continue;
		}
		int fadeLength = (int) (outRate * 0.003);
		if (fadeLength < 8) {
			fadeLength = 8;
		}
		if (fadeLength > length) {
			fadeLength = length;
		}
		double step = t->rate / outRate;
		double pos = t->pos;
		int n;
		for (n = 0; n < fadeLength; ++n) {
			int32_t index = (int32_t) pos;
			if (!t->loop && (uint32_t) index >= t->size) {
				break;
			}
			float v = _value(t, pos, step);
			float g = 1.f - (float) n / fadeLength;
			out[n][0] += v * t->volA * g;
			out[n][1] += v * t->volB * g;
			pos += step;
			if (t->loop && pos >= t->size) {
				t->looped = true;
				pos = t->loopStart + fmod(pos - t->loopStart, (double) (t->size - t->loopStart));
			}
		}
		t->fade = 0;
	}
	for (i = 0; i < MP2K_MAX_SOUND_CHANNELS; ++i) {
		struct GBAAudioHQChannel* ch = &mixer->hq[i];
		if (!ch->playing) {
			continue;
		}
		const uint8_t* sc = info ? info + HQ_SI_CHANNELS + HQ_SC_SIZE * i : NULL;
		float targetA, targetB;
		bool ranOut = false;
		if (sc && !ch->stopping) {
			targetA = sc[HQ_SC_ENV_RIGHT] / 256.f;
			targetB = sc[HQ_SC_ENV_LEFT] / 256.f;
			ch->rate = sc[HQ_SC_TYPE] & HQ_TYPE_FIXED ? (double) pcmFreq : (double) _u32(sc + HQ_SC_FREQUENCY);
		} else {
			// stopped by the game: a sample that runs out within two frames plays to its end
			// (the game stopped it because it ended), anything else fades out in this frame
			ranOut = !ch->loop && ch->size - ch->pos <= 2.0 * length * ch->rate / outRate;
			targetA = ranOut ? ch->volA : 0.f;
			targetB = ranOut ? ch->volB : 0.f;
		}
		double rate = ch->rate;
		double step = rate / outRate;
		float volA = ch->volA, volB = ch->volB;
		float dA = (targetA - volA) / length, dB = (targetB - volB) / length;
		double pos = ch->pos;
		int n;
		for (n = 0; n < length; ++n) {
			int32_t index = (int32_t) pos;
			if (!ch->loop && (uint32_t) index >= ch->size) {
				break;
			}
			float v = _value(ch, pos, step);
			out[n][0] += v * volA;
			out[n][1] += v * volB;
			volA += dA;
			volB += dB;
			pos += step;
			if (ch->loop && pos >= ch->size) {
				ch->looped = true;
				pos = ch->loopStart + fmod(pos - ch->loopStart, (double) (ch->size - ch->loopStart));
			}
		}
		ch->pos = pos;
		ch->volA = targetA;
		ch->volB = targetB;
		if ((ch->stopping && !ranOut) || (!ch->loop && ch->pos >= ch->size)) {
			if (ch->stopping) {
				++mixer->events[ranOut ? 6 : 5];
			}
			ch->playing = false;
			ch->stopping = false;
		}
	}
}

static void _mp2kVblank(struct GBAAudioMixer* mixer) {
	struct GBAAudio* audio = mixer->p;
	bool want = GBAAudioMixerHQ() && mixer->contextAddress && !mixer->unsupported;
	if (!want) {
		if (mixer->active) {
			mixer->active = false;
			audio->externalMixing = false;
			_reset(mixer);
		}
		return;
	}
	// the samples up to now still from what was mixed so far
	GBAAudioSample(audio, mTimingCurrentTime(&audio->p->timing));

	int reverb = 0, period = 0;
	if (_update(mixer, &reverb, &period) < 0) {
		// the engine stopped (or is gone): silent like the stopped DMA - the game's own (silent)
		// FIFOs until it runs again
		if (mixer->active) {
			mixer->active = false;
			audio->externalMixing = false;
			_reset(mixer);
		}
		return;
	}
	// one frame of output at the current sample rate, topped up so about 48 samples wait in
	// the ring when the next frame starts (played sample by sample: nothing dropped or doubled)
	double length = (double) VIDEO_TOTAL_LENGTH / audio->sampleInterval + mixer->segmentFraction;
	int whole = (int) length;
	mixer->segmentFraction = length - whole;
	int waiting = (int) (mixer->outWrite - mixer->outRead);
	whole += (48 - waiting) / 4;
	if (whole < 0) {
		whole = 0;
	}
	if (whole > GBA_HQ_MAX_SEGMENT) {
		whole = GBA_HQ_MAX_SEGMENT;
	}
	if (waiting + whole >= GBA_HQ_RING) {
		whole = GBA_HQ_RING - 1 - waiting;
	}
	_render(mixer, whole, reverb, period);
	const float (*seg)[2] = (const float (*)[2]) mixer->history[mixer->frame];
	int n;
	for (n = 0; n < whole; ++n) {
		uint32_t w = (mixer->outWrite + n) & (GBA_HQ_RING - 1);
		mixer->out[w][0] = seg[n][0];
		mixer->out[w][1] = seg[n][1];
	}
	mixer->outWrite += whole;
	mixer->sinceVblank = 0;
	mixer->active = true;
	audio->externalMixing = true;
}

static void _mp2kStep(struct GBAAudioMixer* mixer) {
	if (!mixer->active) {
		return;
	}
	if (mixer->outRead != mixer->outWrite) {
		uint32_t r = mixer->outRead & (GBA_HQ_RING - 1);
		mixer->outA = mixer->out[r][0];
		mixer->outB = mixer->out[r][1];
		++mixer->outRead;
	}
	else {
		// (empty - only if the emulation ran far ahead of the frames: the last value again)
		++mixer->underflows;
	}
}
