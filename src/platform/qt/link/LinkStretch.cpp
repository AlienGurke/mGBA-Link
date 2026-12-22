// Fast forward with the sound at its normal pitch, see LinkStretch.h
// GPL-3.0-or-later.
#include "LinkStretch.h"

#include <SoundTouch.h>

#include <algorithm>
#include <cmath>
#include <memory>

namespace Link
{
namespace Stretch
{
int Run(const int16_t* in, int inFrames, int16_t* out, int outFrames, int rate, bool restart)
{
    static std::unique_ptr<soundtouch::SoundTouch> st;
    static int stRate = 0;
    static double ratio = 1.0;
    static bool first = true;
    if (outFrames <= 0 || rate <= 0) return 0;
    if (!st || stRate != rate)
    {
        st = std::make_unique<soundtouch::SoundTouch>();
        st->setChannels(2);
        st->setSampleRate((unsigned)rate);
        st->setPitch(1.0);
        stRate = rate;
        restart = true;
    }
    if (restart)
    {
        st->clear();
        first = true;
    }
    // the tempo as in melonDS-Link: what came in against what goes out, kept so that SoundTouch
    // holds about 1/8 s
    const double delta = (double)outFrames / rate;
    double now = (double)std::max(inFrames, 1) / outFrames;
    if (first)
    {
        // (the first piece holds only what was left of normal speed)
        ratio = std::clamp(now, 1.0, 4.0);
        first = false;
    }
    const double backlog = st->numSamples() / (rate * 0.25);
    const double tweak = (backlog - 0.5) * (delta / 0.050);
    now *= std::pow(std::max(0.05, 1.0 + 2.0 * tweak), tweak < 0 ? 3.0 : 1.0);
    ratio += (1.0 - std::exp(-delta / 0.25)) * (now - ratio);
    ratio = std::clamp(ratio, 0.05, 40.0);
    st->setTempo(ratio);
    if (backlog <= 4.0 && inFrames > 0) st->putSamples(in, (unsigned)inFrames);
    return (int)st->receiveSamples(out, (unsigned)outFrames);
}
}
}
