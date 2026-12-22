// Fast forward with the sound at its normal pitch, as in melonDS-Link (SoundTouch, LGPL-2.1).
// GPL-3.0-or-later.
#pragma once

#include <cstdint>

namespace Link
{
namespace Stretch
{
// see mSDLAudioStretcher in sdl-audio.h (called by the sound thread only)
int Run(void** state, const int16_t* in, int inFrames, int16_t* out, int outFrames, int rate, bool restart);
}
}
