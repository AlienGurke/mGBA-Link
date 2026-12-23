// mGBA-Link: what mGBA needs from the 3DS link, see LinkMgba.h
// Copyright mGBA-Link contributors, GPL-3.0-or-later (see README).

#include "LinkMgba.h"
#ifdef BUILD_SDL
#include "platform/sdl/sdl-audio.h"
#endif
#include <ctime>
#include <filesystem>
#include <thread>
#include <vector>
#include "LinkFramePacer.h"

#include <atomic>
#include <cmath>
#include <chrono>

#include <QCoreApplication>
#include <QDir>
#include <QMetaObject>
#include <QPointer>
#include <QStringList>

#include "LinkActivity.h"
#include "LinkClient.h"
#include "LinkLang.h"
#include "LinkSession.h"

#include <QWidget>
#include <algorithm>
#include <cstdio>

// used by the ported melonDS-Link code (LinkSession.cpp, LinkLang.cpp)
QString emuDirectory;
QString linkDirectory;
QStringList linkMoveNotes;

namespace Link::Mgba
{

namespace
{
// EEPROM saves (512 bytes, 8 KB): open_agb_firm (the GBA hardware of the 3DS) keeps every
// 8-byte block in the other byte order than emulators do; the same turn goes both ways
bool isEeprom(size_t size) { return size == 0x200 || size == 0x2000; }
void turnBlocks(std::vector<uint8_t>& d)
{
    for (size_t i = 0; i + 8 <= d.size(); i += 8) std::reverse(d.begin() + i, d.begin() + i + 8);
}
// the 3DS's save -> mGBA's file
void toLocal(std::vector<uint8_t>& d)
{
    if (isEeprom(d.size())) turnBlocks(d);
}
// mGBA's file (or its save in memory) -> the 3DS's: without the 16 bytes of clock data mGBA
// adds to the file of a game with a clock (open_agb_firm keeps none; the clock is the 3DS's)
void toRemote(std::vector<uint8_t>& d)
{
    if (d.size() > 16 && (d.size() & 0xFF) == 16) d.resize(d.size() - 16);
    if (isEeprom(d.size())) turnBlocks(d);
}
}

void Init(const QString& configDir, bool german)
{
    emuDirectory = configDir;
    Session::ToLocal = toLocal;
    Session::ToRemote = toRemote;
    linkDirectory = configDir + "/mGBA-Link";
    QDir().mkpath(linkDirectory);
    InitLanguages(german ? "de" : "en");
    // mGBA ends: the connection first (its threads), while Qt is still there
    if (QCoreApplication* app = QCoreApplication::instance())
        QObject::connect(app, &QCoreApplication::aboutToQuit, [] { Shutdown(); });
}

void Connect(const QString& host, const QStringList& others)
{
    std::vector<std::string> o;
    for (const QString& h : others) o.push_back(h.toStdString());
    Get().Connect(host.toStdString(), o);
}

void Disconnect()
{
    Get().Disconnect();
}

int State()
{
    switch (Get().GetState())
    {
    case Link::State::Connected: return 2;
    case Link::State::Connecting: return 1;
    default: return 0;
    }
}

QString Host()
{
    return QString::fromStdString(Get().GetHost());
}

void SetFind(bool on)
{
    Get().optionFind = on;
}

void SetKnownHosts(const QStringList& hosts, const QStringList& consoles)
{
    std::vector<std::string> h, c;
    for (const QString& s : hosts) h.push_back(s.toStdString());
    for (const QString& s : consoles) c.push_back(s.toStdString());
    Get().SetKnownHosts(h, c);
}

void SetOnHostFound(QObject* context, std::function<void(const QString&, const QString&)> found)
{
    QPointer<QObject> ctx(context);
    Get().SetOnHostFound([ctx, found](const std::string& host, const std::string& console)
    {
        // (the worker thread): over to the UI thread
        if (!ctx) return;
        const QString h = QString::fromStdString(host), c = QString::fromStdString(console);
        QMetaObject::invokeMethod(ctx.data(), [ctx, found, h, c]
        {
            if (ctx && found) found(h, c);
        }, Qt::QueuedConnection);
    });
}

void SetH264(bool on)
{
    Get().optionH264 = on;
}

bool H264Available()
{
    return Client::H264Available();
}

bool PopMessage(QString& msg)
{
    std::string m;
    if (!Get().PopMessage(m)) return false;
    msg = QString::fromStdString(m);
    return true;
}

QString Tr(const char* key)
{
    return Link::Tr(key);
}

void GameChanged()
{
    Get().GameChanged();
}

void Shutdown()
{
    // the game's play time up to now into its file first (the background thread ends)
    Activity::End();
    // a save on its way to the 3DS gets its moment (and its backup), then the connection goes
    Session::Get().Shutdown();
    Get().Disconnect();
    WaitBackground(2000);
}

QString SessionTick(QWidget* parent, const QString& saveDir)
{
    return QString::fromStdString(Session::Get().Tick(parent, saveDir.toStdString()));
}

void SetActiveGame(const QString& game, const QString& localSave)
{
    Session::Get().SetActiveGame(game.toStdString(), localSave.toStdString());
}

void ClearActiveGame()
{
    Session::Get().ClearActiveSave();
}

void SaveData(const QString& game, const void* data, size_t len)
{
    if (game.isEmpty() || !data || len == 0) return;
    std::vector<uint8_t> d((const uint8_t*)data, (const uint8_t*)data + len);
    toRemote(d);
    Session::Get().OnGameSaved(game.toStdString(), d);
}

void CheckStartSave(const QString& game, const void* data, size_t len)
{
    if (game.isEmpty()) return;
    std::vector<uint8_t> d;
    if (data && len) d.assign((const uint8_t*)data, (const uint8_t*)data + len);
    toRemote(d);
    Session::Get().CheckStartSave(game.toStdString(), d);
}

bool Preparing() { return Session::Get().Preparing(); }
bool ActiveOn3ds() { return Get().GetState() == State::Connected && !Get().IsIdle(); }

void SendSession(const QString& running, bool launchDone)
{
    Session::Get().SendSession(running.toStdString(), launchDone);
}

void RequestOnPcSync()
{
    Session::Get().RequestOnPcSync();
}

uint32_t ConnectionCount() { return Get().ConnectionCount(); }
bool LaunchWaiting() { return Get().HasLaunchRequest(); }
bool TakeStopRequest() { return Get().TakeStopRequest(); }
bool TakeResumeRequest() { return Get().TakeResumeRequest(); }
bool TakeScreenshotRequest() { return Get().TakeScreenshotRequest(); }
bool MenuPause() { return Get().GetState() == State::Connected && Get().menuPause.load(); }
bool StateKnown() { return Get().stateKnown.load(); }
bool LidClosed() { return Get().GetState() == State::Connected && Get().GetConsoleState().lidClosed; }
bool FastForwarding()
{
    uint32_t keys = 0;
    bool ff = false;
    return GbaKeys(keys, ff) && ff;
}
bool FastForwardMute() { return Get().GetState() == State::Connected && Get().ffMute.load(); }

void SetStatusText(const QString& text)
{
    const std::string t = text.toStdString();
    Background([t] { Get().SetStatusText(t); });
}

QString Tr3DS(const char* key)
{
    return QString::fromStdString(Get().Tr3DS(key));
}

namespace
{
// how the emulation runs while connected (the log, every 10 s): frames, and what the link's
// parts in the emulation thread cost - so a slow game can be told apart from a slow link
struct EmuStats
{
    int64_t since = 0, lastFrameUs = 0;
    uint32_t frames = 0, longFrames = 0, keyCalls = 0, picCalls = 0;
    int64_t longestFrameUs = 0, keyUs = 0, keyMaxUs = 0, picUs = 0, picMaxUs = 0;
};
EmuStats g_emu;   // (emulation thread only)
int64_t nowUs()
{
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}
#ifdef BUILD_SDL
// clicks the check on the way to the sound card found (sdl-audio.c): count them in the log and
// save the first few as WAV files (1 s before, 1 s after) in Debug/sound-clicks
void soundClickCheck()
{
    int biggest = 0;
    const unsigned clicks = mSDLAudioTakeClicks(&biggest);
    static int saved = 0;
    std::vector<int16_t> pcm(48000 * 2 * 2);
    unsigned rate = 48000;
    // (WAVs only while looking into clicks: off now, the counts stay in the log)
    constexpr int kMaxSaved = 0;
    const bool have = saved < kMaxSaved && mSDLAudioClickSnapshot(pcm.data(), 96000 > pcm.size() / 2 ? pcm.size() / 2 : 96000, &rate);
    if (clicks)
    {
        char line[200];
        snprintf(line, sizeof(line), "sound: the click check found %u jumps (biggest %d)%s", clicks, biggest,
                 have ? " - the first one saved in Debug/sound-clicks" : "");
        Session::Log(line);
    }
    if (!have) return;
    ++saved;
    const std::string dir = Session::DebugDir() + "/sound-clicks";
    std::thread([pcm = std::move(pcm), rate, dir]() {
        std::error_code ec;
        std::filesystem::create_directories(std::filesystem::u8path(dir), ec);
        char name[64];
        const std::time_t t = std::time(nullptr);
        std::tm tmv{};
#ifdef _WIN32
        localtime_s(&tmv, &t);
#else
        localtime_r(&t, &tmv);
#endif
        std::strftime(name, sizeof(name), "/click-%Y%m%d-%H%M%S.wav", &tmv);
        std::FILE* f = std::fopen((dir + name).c_str(), "wb");
        if (!f) return;
        const uint32_t frames = (uint32_t) (pcm.size() / 2), bytes = frames * 4;
        auto w32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
        auto w16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
        std::fwrite("RIFF", 1, 4, f); w32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, f);
        w32(16); w16(1); w16(2); w32(rate ? rate : 48000); w32((rate ? rate : 48000) * 4); w16(4); w16(16);
        std::fwrite("data", 1, 4, f); w32(bytes);
        std::fwrite(pcm.data(), 2, pcm.size(), f);
        std::fclose(f);
    }).detach();
}
#endif

void emuFrameDone(int64_t now)
{
    EmuStats& e = g_emu;
    if (e.lastFrameUs)
    {
        const int64_t d = now - e.lastFrameUs;
        if (d > 25000) e.longFrames++;
        e.longestFrameUs = std::max(e.longestFrameUs, d);
    }
    e.lastFrameUs = now;
    e.frames++;
    if (!e.since) e.since = now;
    if (now - e.since < 10'000'000) return;
    if (Get().GetState() == State::Connected)
    {
        char line[300];
        const double secs = (now - e.since) / 1e6;
        snprintf(line, sizeof(line),
                 "mGBA: %.1f frames/s, %u frames over 25 ms apart (longest %.0f ms); link in the emulation thread: "
                 "buttons %.0f us on average (%.0f at most), picture %.0f us (%.0f at most)",
                 e.frames / secs, e.longFrames, e.longestFrameUs / 1000.0,
                 e.keyCalls ? (double)e.keyUs / e.keyCalls : 0.0, (double)e.keyMaxUs,
                 e.picCalls ? (double)e.picUs / e.picCalls : 0.0, (double)e.picMaxUs);
        Session::Log(line);
    }
    // the sound and the frame timer over the same time (LinkFramePacer)
    const std::string pace = FramePacer::TakeStats();
    if (!pace.empty()) Session::Log(pace);
#ifdef BUILD_SDL
    soundClickCheck();
#endif
    e = EmuStats{};
    e.since = now;
    e.lastFrameUs = now;
}
}

namespace
{
// Fast forward: which frames go to the 3DS. Every 2nd at double speed, every 3rd at triple ...
// so about 60 a second, always the same step apart. (Only "at most every 8 ms" before: at double
// speed frames come every 8.3 ms, the 3DS got them 1 or 2 frames apart in turn and only ~39 a
// second - log 22.12. 21:47)
bool fastForwardPick(uint64_t frame, int64_t now)
{
    static int64_t lastUs = 0;      // (emulation thread)
    static double perFrame = 0;     // us, smoothed; 0: just begun
    const int64_t d = now - lastUs;
    lastUs = now;
    if (d > 200000) perFrame = 0;   // (not fast forwarding meanwhile)
    else if (d > 0) perFrame = perFrame > 0 ? perFrame * 0.95 + d * 0.05 : 8333;
    if (perFrame <= 0) return true;
    const uint64_t step = (uint64_t)std::clamp(std::lround(16667.0 / perFrame), 1L, 30L);
    return frame % step == 0;
}

// The number a picture carries is what the 3DS spaces the pictures by (1 = a 60th of a second).
// Fast forward: one step for each picture sent, whatever the game's frames between them - or
// the 3DS would show them at the normal speed and fall behind
uint64_t linkFrameNumber(uint64_t frame, bool fastForward)
{
    static uint64_t last = 0;       // (emulation thread)
    static uint64_t offset = 0;     // (wraps like the sum)
    static uint64_t raw = 0;
    // (another game or a reset: mGBA counts anew, from -1 - ours just goes on)
    if (fastForward || (int64_t)frame <= (int64_t)raw) offset = last + 1 - frame;
    raw = frame;
    last = frame + offset;
    return last;
}
}

void Frame(const uint32_t* px, unsigned width, unsigned height, unsigned stride, uint64_t frame, bool fastForward)
{
    const int64_t t0 = nowUs();
    emuFrameDone(t0);
    if (!px || width != 240 || height != 160 || stride < 240) return;
    Client& c = Get();
    if (!c.WantsVideo()) return;
    struct Count { int64_t t0; ~Count() { const int64_t d = nowUs() - t0; g_emu.picUs += d; g_emu.picCalls++; g_emu.picMaxUs = std::max(g_emu.picMaxUs, d); } } count { t0 };
    // every frame at normal speed: mGBA makes them in small bursts (two within a few ms, as
    // the sound takes them) - a time limit dropped every second one of those and the 3DS got
    // about 30 pictures a second. The pictures carry the frame number, so the 3DS shows them
    // evenly. Fast forward: about 60 a second (far more frames than the WiFi takes)
    if (fastForward && !fastForwardPick(frame, t0)) return;
    c.SubmitGba(px, false, linkFrameNumber(frame, fastForward), stride);
}

namespace
{
// FrameGL -> painter thread: the last frame finished with the OpenGL renderer (0: none yet)
std::atomic<uint64_t> g_glSeq { 0 };
std::atomic<uint64_t> g_glFrame { 0 };
}

void FrameGL(uint64_t frame, bool fastForward)
{
    const int64_t now = nowUs();
    emuFrameDone(now);
    if (fastForward && !fastForwardPick(frame, now)) return;
    g_glFrame.store(linkFrameNumber(frame, fastForward), std::memory_order_relaxed);
    g_glSeq.fetch_add(1, std::memory_order_release);
}

bool WantsGLFrame(uint64_t& frame)
{
    static uint64_t lastSeq = 0;    // (painter thread)
    const uint64_t seq = g_glSeq.load(std::memory_order_acquire);
    if (seq == lastSeq) return false;
    if (!Get().WantsVideo()) { lastSeq = seq; return false; }
    lastSeq = seq;
    frame = g_glFrame.load(std::memory_order_relaxed);
    return true;
}

void SubmitGLFrame(const uint32_t* px, uint64_t frame)
{
    if (!px) return;
    Client& c = Get();
    if (!c.WantsVideo()) return;
    c.SubmitGba(px, false, frame, 240);
}

bool GbaKeys(uint32_t& keys, bool& fastForward)
{
    const int64_t t0 = nowUs();
    struct Count { int64_t t0; ~Count() { const int64_t d = nowUs() - t0; g_emu.keyUs += d; g_emu.keyCalls++; g_emu.keyMaxUs = std::max(g_emu.keyMaxUs, d); } } count { t0 };
    keys = 0;
    fastForward = false;
    Client& c = Get();
    if (c.GetState() != State::Connected) return false;
    const InputSnapshot in = c.GetInput();
    // (LINK_INPUT_IDLE: another emulator is the active one on the 3DS - no buttons)
    if (!in.valid || (in.flags & LINK_INPUT_IDLE)) return false;
    // the 3DS HID bits 0..9 are A, B, Select, Start, Right, Left, Up, Down, R, L - as the GBA's
    keys = in.keys & 0x3FF;
    if (in.keys & LINK_KEY_CPAD_RIGHT) keys |= 1u << 4;
    if (in.keys & LINK_KEY_CPAD_LEFT)  keys |= 1u << 5;
    if (in.keys & LINK_KEY_CPAD_UP)    keys |= 1u << 6;
    if (in.keys & LINK_KEY_CPAD_DOWN)  keys |= 1u << 7;
    // left and right (up and down) at once: a GBA can't do that, some games misbehave
    if ((keys & (3u << 4)) == (3u << 4)) keys &= ~(3u << 4);
    if ((keys & (3u << 6)) == (3u << 6)) keys &= ~(3u << 6);
    fastForward = (in.keys & LINK_KEY_ZR) || (in.flags & LINK_INPUT_FASTFWD);
    return true;
}


// ------------------------------------------------------------------ play time

void PlayGameStarted(const void* rom, size_t romSize, const char* baseName)
{
    Activity::GameStarted(static_cast<const uint8_t*>(rom), rom ? romSize : 0, baseName);
}

void PlayFrame() { Activity::FrameDone(); }
void PlayGameEnded() { Activity::GameEnded(); }
void SetPlayTimeEnabled(bool on) { Activity::SetEnabled(on); }
bool PlayTimeEnabled() { return Activity::Enabled(); }
void SetPlayTimeSend(bool on) { Activity::SetSend(on); }
bool PlayTimeSend() { return Activity::Send(); }
QString OpenDashboard() { return QString::fromStdString(Activity::OpenDashboard()); }
QString PlayTimeFolder() { return QString::fromStdString(Activity::Folder()); }

}
