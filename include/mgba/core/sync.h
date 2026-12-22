/* Copyright (c) 2013-2016 Jeffrey Pfau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#ifndef M_CORE_SYNC_H
#define M_CORE_SYNC_H

#include <mgba-util/common.h>

CXX_GUARD_START

#include <mgba-util/threading.h>

struct mCoreSync {
	int videoFramePending;
	bool videoFrameWait;
	Mutex videoFrameMutex;
	Condition videoFrameAvailableCond;
	Condition videoFrameRequiredCond;

	bool audioWait;
	Condition audioRequiredCond;
	Mutex audioBufferMutex;

	float fpsTarget;

	// mGBA-Link: fast forward with the sound at its normal pitch - how many times faster (0:
	// off) and the frames per second of normal speed. The sound is then made as at normal
	// speed, so there is this many times more of it, and the sound output shortens it.
	// (both under audioBufferMutex)
	float audioStretch;
	float audioFps;
};

void mCoreSyncPostFrame(struct mCoreSync* sync);
void mCoreSyncForceFrame(struct mCoreSync* sync);
bool mCoreSyncWaitFrameStart(struct mCoreSync* sync);
void mCoreSyncWaitFrameEnd(struct mCoreSync* sync);
void mCoreSyncSetVideoSync(struct mCoreSync* sync, bool wait);

struct blip_t;
bool mCoreSyncProduceAudio(struct mCoreSync* sync, const struct blip_t*, size_t samples);
void mCoreSyncLockAudio(struct mCoreSync* sync);
void mCoreSyncUnlockAudio(struct mCoreSync* sync);
void mCoreSyncConsumeAudio(struct mCoreSync* sync);

// mGBA-Link: how much sound the emulation makes ahead before it waits (with `samples` as the
// setting says), and the most the buffer may hold - more of both while fast forward is stretched
size_t mCoreSyncAudioTarget(const struct mCoreSync* sync, size_t samples);
size_t mCoreSyncAudioLimit(const struct mCoreSync* sync, size_t samples);

CXX_GUARD_END

#endif
