// mGBA-Link: an even frame timer for the emulation thread, see LinkFramePacer.h
// GPL-3.0-or-later.
#include "LinkFramePacer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <cstring>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#include <timeapi.h>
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
    Clock::time_point lastReturn{};   // when the last frame's wait ended (its work began)
    Clock::time_point next;
    double avgFill = 0;
};
thread_local State st;   // (one per emulation thread: every window has its own)

struct Stats
{
    uint32_t frames = 0, paced = 0, catchUps = 0, gaps = 0;
    uint32_t late2 = 0;          // frame starts more than 2 ms after they were due
    double workSum = 0, workMax = 0;   // ms between a frame's start and its end (emulation)
    double lateMax = 0;          // ms
    double fillSum = 0, minFillShare = 2, adjustSum = 0;
    uint32_t buffer = 0;
    double targetShare = 0;
};
std::mutex statsLock;
Stats stats;
std::atomic<bool> hqEnabled{false};
std::atomic<uint32_t> hqFrames{0}, hqActiveFrames{0}, hqUnderflows{0};

// until "due": a high resolution timer of this thread's own (not timeBeginPeriod, which
// changes the timer of the whole program), the last bit by looking at the clock
std::atomic<int> waitKind{0};   // for the log: 1 high resolution timer, 2 Sleep at 1 ms

void waitUntil(Clock::time_point due)
{
    using namespace std::chrono;
#ifdef _WIN32
    // a high resolution timer of this thread's own; if Windows has none (before Windows 10
    // 1803), Sleep with the timer at 1 ms (else Sleep wakes up to 15.6 ms late). Then the last
    // 1.5 ms by looking at the clock.
    constexpr auto margin = microseconds(1500);
    thread_local struct Timer
    {
        HANDLE h = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
        Timer()
        {
            if (!h)
            {
                timeBeginPeriod(1);
                waitKind = 2;
            }
            else
                waitKind = 1;
        }
        ~Timer() { if (h) CloseHandle(h); }
    } timer;
    auto now = Clock::now();
    if (due - now > margin + microseconds(500))
    {
        if (timer.h)
        {
            LARGE_INTEGER rel;   // negative: relative, in 100 ns
            rel.QuadPart = -(LONGLONG)(duration_cast<nanoseconds>(due - margin - now).count() / 100);
            if (SetWaitableTimer(timer.h, &rel, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer.h, INFINITE);
        }
        else
        {
            const auto ms = duration_cast<milliseconds>(due - margin - now).count();
            if (ms > 0) Sleep((DWORD)ms);
        }
    }
#else
    constexpr auto margin = microseconds(300);
    if (due - Clock::now() > margin + microseconds(200)) std::this_thread::sleep_until(due - margin);
#endif
    while (Clock::now() < due) std::this_thread::yield();
}
}

// the emulation thread a little before others (THREAD_PRIORITY_HIGHEST), so it is woken on
// time when the PC is busy. Not MMCSS ("Games"): it takes the priority away again for a part of
// every 10 ms from a thread that uses much time (frames up to 33 ms late, log 20.12. 22:00).
// And no "power throttling" (EcoQoS) for the thread and the program: Windows otherwise puts a
// thread that waits most of the time on the slow cores / at a low clock - the log showed a
// frame taking 2.8 ms for a while and then 8-11 ms (up to 34) for minutes, frames started late
// and the sound ran low (log 20.12. 22:38).
void raisePriority()
{
#ifdef _WIN32
    thread_local bool done = false;
    if (done) return;
    done = true;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    struct PowerThrottlingState
    {
        ULONG Version, ControlMask, StateMask;
    };
    // (looked up: these exist from Windows 8 / 10 on)
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    typedef BOOL(WINAPI * SetThreadInfo)(HANDLE, int, LPVOID, DWORD);
    typedef BOOL(WINAPI * SetProcessInfo)(HANDLE, int, LPVOID, DWORD);
    auto setThread = k32 ? (SetThreadInfo)(void*)GetProcAddress(k32, "SetThreadInformation") : nullptr;
    auto setProcess = k32 ? (SetProcessInfo)(void*)GetProcAddress(k32, "SetProcessInformation") : nullptr;
    // ThreadPowerThrottling = 3, ProcessPowerThrottling = 4; EXECUTION_SPEED = 1,
    // IGNORE_TIMER_RESOLUTION = 4 (process); state 0 = off
    if (setThread)
    {
        PowerThrottlingState t{1, 1, 0};
        setThread(GetCurrentThread(), 3, &t, sizeof(t));
    }
    if (setProcess)
    {
        PowerThrottlingState p{1, 1 | 4, 0};
        setProcess(GetCurrentProcess(), 4, &p, sizeof(p));
    }
#endif
}

void SetEnabled(bool on) { enabled = on; }

std::atomic<const char*> hqOffWhy{nullptr};
std::atomic<uint32_t> hqOffValue{0};
void SetHqSound(bool on, bool active, uint32_t underflowsTotal, const char* offWhy, uint32_t offValue)
{
    hqOffWhy = offWhy;
    hqOffValue = offValue;
    hqUnderflows = underflowsTotal;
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
    if (st.running && st.lastReturn != Clock::time_point{})
    {
        const double work = std::chrono::duration<double, std::milli>(now - st.lastReturn).count();
        add.workSum = work;
        add.workMax = work;
    }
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
    st.lastReturn = Clock::now();
    std::lock_guard<std::mutex> l(statsLock);
    stats.frames += add.frames;
    stats.workSum += add.workSum;
    stats.workMax = std::max(stats.workMax, add.workMax);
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

std::atomic<uint32_t> hqEvents[7];
std::mutex restartLock;
int32_t restartCopy[4][5];
uint32_t restartCopyCount = 0;
std::atomic<uint32_t> hqPulses[3];
void SetHqEvents(const uint32_t* events, int count, const int32_t (*restarts)[5], uint32_t restartCount, const uint32_t* pulses)
{
    if (pulses)
        for (int i = 0; i < 3; ++i) hqPulses[i] = pulses[i];
    for (int i = 0; i < count && i < 7; ++i) hqEvents[i] = events[i];
    if (restarts)
    {
        std::lock_guard<std::mutex> l(restartLock);
        if (restartCount != restartCopyCount)
        {
            memcpy(restartCopy, restarts, sizeof(restartCopy));
            restartCopyCount = restartCount;
        }
    }
}

std::atomic<uint64_t> consumedSamples{0};
std::atomic<unsigned> consumedCalls{0};
std::atomic<int> consumedRate{0};
std::atomic<const char*> cardInfo{nullptr};
void AddConsumed(uint64_t samples, int rate, unsigned calls, const char* driverInfo)
{
    cardInfo = driverInfo;
    consumedSamples += samples;
    consumedCalls += calls;
    if (rate > 0) consumedRate = rate;
}

std::string TakeStats()
{
    // how fast the sound card took the sound since the last line (it should be its own rate;
    // less: it was not asked often enough, the emulation then has to slow down)
    static Clock::time_point lastTake{};
    const auto takeNow = Clock::now();
    const double takeSecs = lastTake == Clock::time_point{} ? 0.0 : std::chrono::duration<double>(takeNow - lastTake).count();
    lastTake = takeNow;
    const uint64_t took = consumedSamples.exchange(0);
    const unsigned tookCalls = consumedCalls.exchange(0);
    char card[260] = "";
    if (takeSecs > 1.0 && consumedRate > 0)
    {
        const char* ci = cardInfo.load();
        snprintf(card, sizeof(card), "; the sound card took %.0f samples/s (it runs at %d), %.0f times/s (%s)",
                 took / takeSecs, consumedRate.load(), tookCalls / takeSecs, ci && *ci ? ci : "?");
    }
    Stats s;
    {
        std::lock_guard<std::mutex> l(statsLock);
        s = stats;
        stats = Stats{};
    }
    char hq[900];
    const uint32_t hf = hqFrames.exchange(0), ha = hqActiveFrames.exchange(0);
    static uint32_t lastUnderflows = 0;
    const uint32_t uf = hqUnderflows.load();
    const uint32_t newUnderflows = uf >= lastUnderflows ? uf - lastUnderflows : uf;
    lastUnderflows = uf;
    snprintf(hq, sizeof(hq), "; HQ sound %s%s, its samples late %u times", hqEnabled ? "on" : "off",
             hqEnabled ? (ha == 0 ? " (not in use: the game's own sound)" : ha < hf ? " (in use part of the time)" : " (in use)") : "",
             newUnderflows);
    {
        static uint32_t last[7] = {};
        uint32_t d[7];
        bool any = false;
        for (int i = 0; i < 7; ++i)
        {
            const uint32_t v = hqEvents[i].load();
            d[i] = v >= last[i] ? v - last[i] : v;
            last[i] = v;
            any = any || d[i];
        }
        if (any && hqEnabled)
        {
            const size_t used = strlen(hq);
            snprintf(hq + used, sizeof(hq) - used,
                     ", notes: %u new, %u other sample, %u restarted (back) %u (jump), %u replaced while sounding, "
                     "stopped %u faded %u to the end",
                     d[0], d[1], d[2], d[3], d[4], d[5], d[6]);
            if (d[2])
            {
                std::lock_guard<std::mutex> l(restartLock);
                const uint32_t n = std::min<uint32_t>(4, restartCopyCount);
                for (uint32_t k = 0; k < n; ++k)
                {
                    const int32_t* r = restartCopy[(restartCopyCount - 1 - k) & 3];
                    const size_t u = strlen(hq);
                    snprintf(hq + u, sizeof(hq) - u, "%s ch%d %d->%d of %d loop %d", k ? "," : " (last:", r[0], r[1], r[2], r[3], r[4]);
                }
                const size_t u = strlen(hq);
                if (n) snprintf(hq + u, sizeof(hq) - u, ")");
            }
        }
    }
    {
        static uint32_t lastP[3] = {};
        uint32_t d[3];
        for (int i = 0; i < 3; ++i)
        {
            const uint32_t v = hqPulses[i].load();
            d[i] = v >= lastP[i] ? v - lastP[i] : v;
            lastP[i] = v;
        }
        if (hqEnabled && (d[0] || d[1]))
        {
            const size_t used = strlen(hq);
            snprintf(hq + used, sizeof(hq) - used, ", one-sample spikes: HQ part %u, PSG part %u (%u right after the frame's mixing)", d[0], d[1], d[2]);
        }
    }
    if (const char* why = hqOffWhy.load())
    {
        const size_t used = strlen(hq);
        snprintf(hq + used, sizeof(hq) - used, ", off for this game: %s 0x%X", why, hqOffValue.load());
    }
    char line[1600];
    if (!s.frames)
    {
        if (!s.gaps) return {};
        snprintf(line, sizeof(line), "sound: ran dry %u times (frame timer not in use)%s%s", s.gaps, hq, card);
        return line;
    }
    snprintf(line, sizeof(line),
             "sound: ran dry %u times; frame timer %s: buffer %u samples, target %.0f %%, %.0f %% full on average "
             "(lowest %.0f %%), speed %+.2f %% on average, %u frames at once (too little sound ahead); "
             "frames started over 2 ms late %u (latest %.1f ms, waiting with %s); a frame took %.1f ms on average (longest %.1f ms)%s%s",
             s.gaps, enabled ? "on" : "off", s.buffer, 100.0 * s.targetShare, 100.0 * s.fillSum / s.frames,
             100.0 * std::min(1.0, s.minFillShare), s.paced ? 100.0 * -s.adjustSum / s.paced : 0.0, s.catchUps, s.late2, s.lateMax,
             waitKind.load() == 1 ? "high resolution timer" : waitKind.load() == 2 ? "Sleep at 1 ms" : "-",
             s.workSum / s.frames, s.workMax, hq, card);
    return line;
}

}
}
