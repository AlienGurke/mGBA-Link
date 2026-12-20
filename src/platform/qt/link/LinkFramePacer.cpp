// mGBA-Link: an even frame timer for the emulation thread, see LinkFramePacer.h
// GPL-3.0-or-later.
#include "LinkFramePacer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace Link
{
namespace FramePacer
{
namespace
{
using Clock = std::chrono::steady_clock;

std::atomic<bool> enabled{true};

struct State
{
    bool running = false;
    bool filling = false;   // just (re)started: no waiting until the buffer is at its target
    double integral = 0;    // the lasting part of the speed correction (the sound card's clock)
    double targetShare = 0.45;   // how full the buffer is kept (more after a dropout)
    Clock::time_point quietSince{};
    Clock::time_point next;
    double avgFill = 0;
};
State st;   // (emulation thread only)

struct Stats
{
    uint32_t frames = 0, paced = 0, catchUps = 0, gaps = 0;
    uint32_t late2 = 0;          // frame starts more than 2 ms after they were due
    double lateMax = 0;          // ms
    double fillSum = 0, minFillShare = 2, adjustSum = 0;
    uint32_t buffer = 0;
    double targetShare = 0;
};
std::mutex statsLock;
Stats stats;
std::atomic<bool> hqEnabled{false};
std::atomic<uint32_t> hqFrames{0}, hqActiveFrames{0};

// until "due": a high resolution timer of this thread's own (not timeBeginPeriod, which
// changes the timer of the whole program), the last bit by looking at the clock
void waitUntil(Clock::time_point due)
{
    using namespace std::chrono;
#ifdef _WIN32
    constexpr auto margin = microseconds(1200);
    thread_local struct Timer
    {
        HANDLE h = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
        ~Timer() { if (h) CloseHandle(h); }
    } timer;
    auto now = Clock::now();
    if (due - now > margin + microseconds(200))
    {
        if (timer.h)
        {
            LARGE_INTEGER rel;   // negative: relative, in 100 ns
            rel.QuadPart = -(LONGLONG)(duration_cast<nanoseconds>(due - margin - now).count() / 100);
            if (SetWaitableTimer(timer.h, &rel, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer.h, INFINITE);
        }
        else
        {
            std::this_thread::sleep_until(due - margin);
        }
    }
#else
    constexpr auto margin = microseconds(300);
    if (due - Clock::now() > margin + microseconds(200)) std::this_thread::sleep_until(due - margin);
#endif
    while (Clock::now() < due) std::this_thread::yield();
}
}

// the emulation thread as a game thread for Windows' scheduler (MMCSS "Games"): woken on time
// even when the PC is busy - else a frame could start several ms late now and then
void raisePriority()
{
#ifdef _WIN32
    thread_local bool done = false;
    if (done) return;
    done = true;
    typedef HANDLE(WINAPI * AvSet)(LPCWSTR, LPDWORD);
    HMODULE avrt = LoadLibraryW(L"avrt.dll");
    AvSet set = avrt ? (AvSet)(void*)GetProcAddress(avrt, "AvSetMmThreadCharacteristicsW") : nullptr;
    DWORD index = 0;
    if (!set || !set(L"Games", &index)) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#endif
}

void SetEnabled(bool on) { enabled = on; }

void SetHqSound(bool on, bool active)
{
    hqEnabled = on;
    ++hqFrames;
    if (active) ++hqActiveFrames;
}
bool Enabled() { return enabled; }

void FrameDone(bool active, double fill, double buffer, double fps, unsigned gaps)
{
    if (gaps)
    {
        std::lock_guard<std::mutex> l(statsLock);
        stats.gaps += gaps;
    }
    // only at normal speed with "sync to audio" (else mGBA's own timing as before)
    if (!enabled || !active || fps <= 0 || buffer < 64)
    {
        st.running = false;
        return;
    }
    const auto now = Clock::now();
    // the target: 45 % of the buffer; after the sound ran dry 6 % more (up to 75 %), and back
    // by 3 % a minute without one - a PC that sometimes starts a frame late gets more sound
    // ahead, one that doesn't keeps the delay small
    if (gaps)
    {
        st.targetShare = std::min(0.75, st.targetShare + 0.06);
        st.quietSince = now;
    }
    else if (st.quietSince == Clock::time_point{})
    {
        st.quietSince = now;
    }
    else if (now - st.quietSince > std::chrono::seconds(60) && st.targetShare > 0.45)
    {
        st.targetShare = std::max(0.45, st.targetShare - 0.03);
        st.quietSince = now;
    }
    const double target = buffer * st.targetShare;
    const double frame = 1.0 / fps;
    const auto frameDur = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(frame));

    Stats add;
    add.frames = 1;
    add.fillSum = fill / buffer;
    add.minFillShare = fill / buffer;
    add.buffer = (uint32_t)buffer;
    if (!st.running || now - st.next > 4 * frameDur)
    {
        // (re)start - after a pause, a stall, fast forward: from now on
        st.running = true;
        st.filling = true;
        st.next = now;
        st.avgFill = fill;
    }
    else if (st.filling && fill < target)
    {
        // just started: the frames at once until there is enough sound ahead
        st.next = now;
        st.avgFill = fill;
        add.catchUps = 1;
    }
    else
    {
        st.filling = false;
        // the sound buffer on average (it goes up and down by a device piece all the time)
        st.avgFill += (fill - st.avgFill) * 0.05;
        if (fill < target * 0.4)
        {
            // far too little sound ahead (start, after a stall): the next frame at once
            st.next = now;
            add.catchUps = 1;
        }
        else
        {
            // half full: the frame as long as it should be; fuller: up to 0.5 % longer,
            // emptier: up to 0.5 % shorter
            // plus a slowly built lasting part, so it really ends up at the target (the sound
            // card's clock is never exactly the PC's; before, the buffer stayed some % low)
            const double e = std::clamp((st.avgFill - target) / target, -1.0, 1.0);
            st.integral = std::clamp(st.integral + e * 0.00002, -0.003, 0.003);
            const double adjust = std::clamp(0.005 * e + st.integral, -0.006, 0.006);
            st.next += std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(frame * (1.0 + adjust)));
            if (st.next < now - 2 * frameDur) st.next = now;   // fell behind (slow PC): no catching up in a burst
            add.paced = 1;
            add.adjustSum = adjust;
            raisePriority();
            if (st.next > now) waitUntil(st.next);
            // how late the frame starts against when it was due
            const double late = std::chrono::duration<double, std::milli>(Clock::now() - st.next).count();
            if (late > 2.0) add.late2 = 1;
            add.lateMax = late;
        }
    }
    std::lock_guard<std::mutex> l(statsLock);
    stats.frames += add.frames;
    stats.paced += add.paced;
    stats.catchUps += add.catchUps;
    stats.fillSum += add.fillSum;
    stats.adjustSum += add.adjustSum;
    stats.minFillShare = std::min(stats.minFillShare, add.minFillShare);
    stats.late2 += add.late2;
    stats.lateMax = std::max(stats.lateMax, add.lateMax);
    stats.buffer = add.buffer;
    stats.targetShare = st.targetShare;
}

std::string TakeStats()
{
    Stats s;
    {
        std::lock_guard<std::mutex> l(statsLock);
        s = stats;
        stats = Stats{};
    }
    char hq[96];
    const uint32_t hf = hqFrames.exchange(0), ha = hqActiveFrames.exchange(0);
    snprintf(hq, sizeof(hq), "; HQ sound %s%s", hqEnabled ? "on" : "off",
             hqEnabled ? (ha == 0 ? " (not in use: the game's own sound)" : ha < hf ? " (in use part of the time)" : " (in use)") : "");
    char line[460];
    if (!s.frames)
    {
        if (!s.gaps) return {};
        snprintf(line, sizeof(line), "sound: ran dry %u times (frame timer not in use)%s", s.gaps, hq);
        return line;
    }
    snprintf(line, sizeof(line),
             "sound: ran dry %u times; frame timer %s: buffer %u samples, target %.0f %%, %.0f %% full on average "
             "(lowest %.0f %%), speed %+.2f %% on average, %u frames at once (too little sound ahead); "
             "frames started over 2 ms late %u (latest %.1f ms)%s",
             s.gaps, enabled ? "on" : "off", s.buffer, 100.0 * s.targetShare, 100.0 * s.fillSum / s.frames,
             100.0 * std::min(1.0, s.minFillShare), s.paced ? 100.0 * -s.adjustSum / s.paced : 0.0, s.catchUps, s.late2, s.lateMax, hq);
    return line;
}

}
}
