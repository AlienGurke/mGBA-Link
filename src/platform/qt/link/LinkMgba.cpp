// mGBA-Link: what mGBA needs from the 3DS link, see LinkMgba.h
// Copyright mGBA-Link contributors, GPL-3.0-or-later (see README).

#include "LinkMgba.h"

#include <atomic>
#include <chrono>

#include <QCoreApplication>
#include <QDir>
#include <QMetaObject>
#include <QPointer>
#include <QStringList>

#include "LinkClient.h"
#include "LinkLang.h"

// used by the ported melonDS-Link code (LinkSession.cpp, LinkLang.cpp)
QString emuDirectory;
QString linkDirectory;
QStringList linkMoveNotes;

namespace Link::Mgba
{

void Init(const QString& configDir, bool german)
{
    emuDirectory = configDir;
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
    Get().Disconnect();
    WaitBackground(2000);
}

bool GbaKeys(uint32_t& keys, bool& fastForward)
{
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

void Frame(const uint32_t* px, unsigned width, unsigned height, unsigned stride, uint64_t frame)
{
    if (!px || width != 240 || height != 160 || stride < 240) return;
    Client& c = Get();
    if (!c.WantsVideo()) return;
    // at most every 8 ms (as melonDS-Link): fast forward makes far more frames than the WiFi takes
    using namespace std::chrono;
    static std::atomic<int64_t> last { 0 };
    const int64_t now = duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
    if (now - last.load(std::memory_order_relaxed) < 8000) return;
    last.store(now, std::memory_order_relaxed);
    c.SubmitGba(px, false, frame, stride);
}

}
