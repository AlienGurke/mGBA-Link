// mGBA-Link: play time on this PC - see LinkActivity.h
// Copyright mGBA-Link contributors, GPL-3.0-or-later (see README).
// The recording follows melonDS-Link's LinkActivity.cpp (github.com/AlienGurke/melonDS-Link);
// here a thread of its own does the files, the emulation thread only notes the game and its
// frames (mGBA calls nothing while a game is paused, so a pause is "no frame for a second").

#include "LinkActivity.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <set>
#include <thread>

#include <QCoreApplication>
#include <QDateTime>
#include <QImage>
#include <QUrl>
#include <QPainter>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTextStream>
#include <QUrl>

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#endif

#include "LinkActivitySync.h"
#include "LinkClient.h"
#include "LinkSession.h"

namespace Link::Activity
{

namespace
{

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;

constexpr char kMagic[8] = {'3', 'D', 'S', 'L', 'P', 'C', 'P', 'L'};
constexpr u32 kVersion = 2;
constexpr u32 kEntrySize = 32;
constexpr u16 kFlagWith3ds = 1;  // played with the 3DS (connected the whole session)
constexpr u16 kFlagClosed = 2;
// no frame for this long: the game is paused (its time ends at its last frame)
constexpr int64_t kPauseMs = 1000;

// (time while the PC is awake: steady_clock goes on in standby on Windows)
int64_t NowMs()
{
#ifdef _WIN32
    // (looked up: mGBA is built for Windows versions before 7 too, its headers do not have it)
    typedef BOOL(WINAPI * Query)(PULONGLONG);
    static const Query query =
        (Query)(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "QueryUnbiasedInterruptTime");
    ULONGLONG t = 0;   // (100 ns)
    if (query && query(&t)) return (int64_t)(t / 10000);
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
#else
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}

std::atomic<bool> enabled{true};
std::atomic<bool> sendOn{true};
std::atomic<int> logs3ds{-1};
std::atomic<u64> logsTid{0};   // the game the answer is for

// --- the game loaded now (set by the emulation thread) ---
std::mutex gameLock;            // loadedCode, loadedName (never held while files are written)
std::atomic<u64> loadedTid{0};
std::atomic<u32> loadedGen{0};  // a new start of a game (also of the same one)
std::atomic<int64_t> lastFrameMs{0};
std::atomic<int64_t> startedMs{0};  // when the game was loaded: frames before do not count
std::atomic<int64_t> resumedMs{0};  // the first frame after loading or a pause
u32 loadedCode = 0;
std::string loadedName;

// --- the background thread ---
std::mutex threadLock;          // the thread itself
std::thread worker;
std::mutex wakeLock;
std::condition_variable wake;
std::atomic<bool> stop{false};
std::atomic<bool> closed{false}; // mGBA closes: nothing starts again
// End() not called (mGBA did not close normally): the thread still ends before it is destroyed
struct Joiner
{
    ~Joiner()
    {
        stop = true;
        wake.notify_all();
        if (worker.joinable()) worker.join();
    }
} joiner;

// --- the session (only touched under sessionLock: the worker, End) ---
std::mutex sessionLock;
// how the open session is kept: on this PC, with the 3DS (the 3DS does not note it itself),
// or not here at all (the 3DS notes it - never for GBA games with a current 3DS app)
enum class Mode { Pc, With3ds, OnThe3ds };
Mode mode = Mode::Pc;
u64 curTid = 0;
u32 curGen = 0;
u32 curCode = 0;
std::string curName;
bool open = false;
qint64 offset = -1;
int64_t playedMs = 0;   // of this entry, before runStart
bool running = false;
int64_t runStart = 0;
int64_t lastWrite = 0;
u16 flags = 0;

QString RootDir()
{
#ifdef _WIN32
    QString base = qEnvironmentVariable("APPDATA");
#else
    QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
#endif
    return base + "/3DS-Link";
}

// this PC's id: kept next to (not in) "activity", shared with melonDS-Link and Azahar-Link
QString PcId()
{
    static std::mutex idLock;
    static QString id;
    std::lock_guard<std::mutex> l(idLock);
    if (!id.isEmpty()) return id;
    QFile f(RootDir() + "/pc-id.txt");
    if (f.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        id = QString::fromUtf8(f.readAll()).trimmed().toUpper();
        f.close();
    }
    if (id.size() != 16)
    {
        id = QString("%1").arg(QRandomGenerator::system()->generate64(), 16, 16, QLatin1Char('0')).toUpper();
        QDir().mkpath(RootDir());
        if (f.open(QIODevice::WriteOnly | QIODevice::Text)) f.write(id.toUtf8() + "\n");
    }
    return id;
}

// activity/pc-<id>: only this PC writes here
QString OwnDir()
{
    const QString dir = QString::fromStdString(Folder()) + "/pc-" + PcId();
    QDir().mkpath(dir);
    return dir;
}

QString FileName() { return OwnDir() + "/mgba.bin"; }

u32 LocalSeconds()
{
    const QDateTime now = QDateTime::currentDateTime();
    return (u32)(now.toSecsSinceEpoch() + now.offsetFromUtc() - 946684800);
}

bool Connected() { return Link::Get().GetState() == Link::State::Connected; }

void EnsurePcFile()
{
    const QString path = OwnDir() + "/pc.txt";
    if (QFile::exists(path)) return;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) return;
    QTextStream out(&f);
    out << "# this PC for Dashboard-Link / 3DS Link - the name can be changed, the id not\n";
    out << "id=" << PcId() << "\n";
    out << "name=" << QSysInfo::machineHostName() << "\n";
}

void NoteTitle(u64 tid, const std::string& name)
{
    if (tid == 0 || name.empty()) return;
    const QString path = OwnDir() + "/titles.txt";
    const QString key = QString("%1").arg(tid, 16, 16, QLatin1Char('0')).toUpper();
    QFile f(path);
    if (f.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        while (!f.atEnd())
            if (QString::fromUtf8(f.readLine()).startsWith(key + '\t')) return;
        f.close();
    }
    if (f.open(QIODevice::Append | QIODevice::Text))
        f.write((key + '\t' + QString::fromStdString(name) + '\n').toUtf8());
}

// as Advance Menu (forwarder.c): crc32, polynomial 0xEDB88320
u32 Crc32(const std::string& s)
{
    u32 c = 0xFFFFFFFFu;
    for (unsigned char ch : s)
    {
        c ^= ch;
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}

// the name Advance Menu shows (homeTitle): the file name without its (Region) and [x] parts
std::string ShownName(const std::string& base)
{
    std::string out;
    int depth = 0;
    for (char c : base)
    {
        if (c == '(' || c == '[') { depth++; continue; }
        if (c == ')' || c == ']') { if (depth) depth--; continue; }
        if (!depth) out += c;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out.empty() ? base : out;
}

bool ValidCode(const uint8_t* header, size_t len)
{
    if (!header || len < 0xB0) return false;
    for (int i = 0; i < 4; i++)
    {
        const u8 c = header[0xAC + i];
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) return false;
    }
    return true;
}

int64_t PlayedNow(int64_t until)
{
    int64_t ms = playedMs;
    if (running && until > runStart) ms += until - runStart;
    return ms;
}

// the last frame (the game's time ends there), never later than now
int64_t RunEnd()
{
    const int64_t now = NowMs(), last = lastFrameMs.load();
    return last > 0 && last < now ? last : now;
}

void Update(bool closing, int64_t until)
{
    if (!open || offset < 0) return;
    if (closing) flags |= kFlagClosed;
    lastWrite = NowMs();
    QFile f(FileName());
    if (!f.open(QIODevice::ReadWrite)) return;
    const u32 s = (u32)(PlayedNow(until) / 1000);
    f.seek(offset + 12);
    f.write((const char*)&s, 4);
    f.seek(offset + 20);
    f.write((const char*)&flags, 2);
    const u64 console = ActivitySync::ConsoleId();
    if ((flags & kFlagWith3ds) && console != 0)
    {
        f.seek(offset + 24);
        f.write((const char*)&console, 8);
    }
}

bool Append()
{
    QFile f(FileName());
    if (!f.open(QIODevice::ReadWrite)) return false;
    char head[16];
    if (f.size() < 16 || f.read(head, 16) != 16 || memcmp(head, kMagic, 8) != 0)
    {
        if (f.size() >= 16) return false;   // not a file of ours: never touched
        f.resize(0);
        f.seek(0);
        f.write(kMagic, 8);
        f.write((const char*)&kVersion, 4);
        f.write((const char*)&kEntrySize, 4);
    }
    else
    {
        u32 size = 0;
        memcpy(&size, head + 12, 4);
        if (size != kEntrySize) return false;   // another layout: never touched
    }
    offset = 16 + (f.size() - 16) / kEntrySize * kEntrySize;   // a cut-off last entry is overwritten
    char e[kEntrySize] = {};
    const u32 start = LocalSeconds();
    memcpy(e, &curTid, 8);
    memcpy(e + 8, &start, 4);
    memcpy(e + 16, &curCode, 4);
    memcpy(e + 20, &flags, 2);
    f.seek(offset);
    return f.write(e, kEntrySize) == kEntrySize && f.resize(offset + kEntrySize);
}

Mode CurrentMode()
{
    if (!Connected()) return Mode::Pc;
    // not known yet (or an answer for another game): nothing is counted for the moment - the
    // answer comes within a second
    if (logsTid.load() != curTid && logsTid.load() != kEveryGame) return Mode::OnThe3ds;
    return logs3ds.load() == 0 ? Mode::With3ds : Mode::OnThe3ds;
}

// a new part of the session in the current way (an entry unless the 3DS notes it)
bool Begin()
{
    mode = CurrentMode();
    playedMs = 0;
    offset = -1;
    if (mode == Mode::OnThe3ds) return true;
    flags = mode == Mode::With3ds ? kFlagWith3ds : 0;
    return Append();
}

void Run()
{
    if (!open)
    {
        EnsurePcFile();
        NoteTitle(curTid, curName);
        if (!Begin()) return;
        open = true;
    }
    if (!running)
    {
        running = true;
        // from its first frame on (the thread notices it up to 250 ms later)
        const int64_t now = NowMs(), first = resumedMs.load();
        runStart = first > startedMs.load() && first <= now && now - first < 2000 ? first : now;
        Update(false, now);
    }
}

// more than half an hour since the game last ran (standby, a long pause): what comes now is a
// session of its own - it all counted for the day the first one began
int64_t runSeen = 0;   // when the game was last seen running (the clock, in seconds)

// The 3DS came or went while the game runs: the session ends there and a new one begins,
// so time with the 3DS counts as the 3DS's and the rest as this PC's.
void Split(bool longBreak)
{
    if (!open || (CurrentMode() == mode && !longBreak)) return;
    const bool wasRunning = running;
    const int64_t now = NowMs();
    playedMs = PlayedNow(now);
    running = false;
    if (offset >= 0 && playedMs < 1000)
    {
        // nothing played in that part: its entry goes again
        QFile f(FileName());
        if (f.open(QIODevice::ReadWrite) && f.size() == offset + kEntrySize) f.resize(offset);
        offset = -1;
    }
    Update(true, now);
    if (!Begin()) { open = false; offset = -1; return; }
    if (wasRunning) { running = true; runStart = now; }
    Update(false, now);
}

void Hold()
{
    if (!open || !running) return;
    const int64_t end = RunEnd();
    playedMs = PlayedNow(end);
    running = false;
    Update(false, end);
}

void Close()
{
    if (!open) return;
    ActivitySync::MarkDirty();   // to the 3DS soon
    const int64_t end = RunEnd();
    playedMs = PlayedNow(end);
    running = false;
    Update(true, end);
    open = false;
    offset = -1;
}

void Tick()
{
    std::lock_guard<std::mutex> l(sessionLock);
    const u64 tid = PlayingTid();   // 0: none, or paused
    const u32 gen = loadedGen.load();
    if (!enabled)
    {
        Close();
        curTid = 0;
        curGen = gen - 1;   // (taken again when it is switched on)
        return;
    }
    if (gen != curGen)
    {
        Close();
        curGen = gen;
        std::lock_guard<std::mutex> g(gameLock);
        curTid = loadedTid.load();
        curCode = loadedCode;
        curName = loadedName;
    }
    else if (curTid != 0 && loadedTid.load() == 0)
    {
        Close();   // the game ended
        curTid = 0;
    }
    if (curTid == 0) return;
    const int64_t wall = tid != 0 ? (int64_t)QDateTime::currentSecsSinceEpoch() : 0;
    Split(tid != 0 && runSeen != 0 && wall - runSeen > 1800);
    if (tid != 0) runSeen = wall;
    if (tid != 0) Run();
    else Hold();
    if (open && running && NowMs() - lastWrite >= 30000)
        Update(false, NowMs());
}

void Loop()
{
    while (!stop)
    {
        Tick();
        std::unique_lock<std::mutex> l(wakeLock);
        wake.wait_for(l, std::chrono::milliseconds(250), [] { return stop.load(); });
    }
}

void EnsureThread()
{
    std::lock_guard<std::mutex> l(threadLock);
    if (worker.joinable() || closed) return;
    stop = false;
    worker = std::thread(Loop);
}

void Wake() { wake.notify_all(); }

}

uint64_t GbaTitleId(const uint8_t* header, size_t len, const std::string& fileName)
{
    if (ValidCode(header, len))
        return (u64)0x47424100 << 32 | (u32)header[0xAC] << 24 | (u32)header[0xAD] << 16 |
               (u32)header[0xAE] << 8 | (u32)header[0xAF];
    if (fileName.empty()) return 0;
    // the file name as Advance Menu has it (at most 255 bytes), A-Z lowercased
    std::string lower = fileName.substr(0, 255);
    for (char& c : lower)
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    return (u64)0x4742412D << 32 | Crc32(lower);
}

void SetEnabled(bool on)
{
    enabled = on;
    Wake();
}
bool Enabled() { return enabled; }

std::string Folder()
{
    const QString dir = RootDir() + "/activity";
    QDir().mkpath(dir);
    return dir.toStdString();
}

void SetSend(bool on) { sendOn = on; }
bool Send() { return sendOn; }

SyncInfo SyncConfig()
{
    EnsurePcFile();
    SyncInfo s;
    s.root = Folder();
    s.pcId = PcId().toStdString();
    s.send = sendOn;
    s.pcName = QSysInfo::machineHostName().toStdString();
    QFile f(OwnDir() + "/pc.txt");
    if (f.open(QIODevice::ReadOnly | QIODevice::Text))
        while (!f.atEnd())
        {
            const QString line = QString::fromUtf8(f.readLine()).trimmed();
            if (line.startsWith("name=") && line.size() > 5) s.pcName = line.mid(5).toStdString();
        }
    return s;
}

std::string OpenDashboard()
{
    QFile tpl(":/link/dashboard.html");
    if (!tpl.open(QIODevice::ReadOnly)) return "no dashboard in this build";
    QByteArray html = tpl.readAll();
    EnsurePcFile();
    // the running session up to now in the file first (else up to 30 s behind)
    {
        std::lock_guard<std::mutex> l(sessionLock);
        if (open && running) Update(false, NowMs());
    }
    // every file in "activity" (this PC, copies of other PCs and of the 3DS), as base64
    const QString root = QString::fromStdString(Folder());
    QByteArray json = "{";
    QDirIterator it(root, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext())
    {
        const QString path = it.next();
        const QString name = it.fileName();
        if (name.contains("-initial") || name.contains("-copy") || name.contains(".part") ||
            it.fileInfo().size() > 32 * 1024 * 1024) continue;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) continue;
        const QString rel = "activity/" + QDir(root).relativeFilePath(path);
        if (json.size() > 1) json += ',';
        json += '"' + rel.toUtf8().replace('\\', "\\\\").replace('"', "\\\"") + "\":\"" + f.readAll().toBase64() + '"';
    }
    json += '}';
    const int head = html.indexOf("<head>");
    html.insert(head < 0 ? 0 : head + 6, "<script>window.__LINK_FILES__=" + json + ";</script>");
    const QString out = RootDir() + "/dashboard.html";
    QFile o(out);
    if (!o.open(QIODevice::WriteOnly) || o.write(html) != html.size()) return "could not write " + out.toStdString();
    o.close();
    QDesktopServices::openUrl(QUrl::fromLocalFile(out));
    return {};
}

uint64_t PlayingTid()
{
    const u64 tid = loadedTid.load();
    if (!tid) return 0;
    const int64_t last = lastFrameMs.load();
    return last > startedMs.load() && NowMs() - last < kPauseMs ? tid : 0;
}

void Set3dsLogs(uint64_t titleId, int v)
{
    logs3ds = v;
    logsTid = titleId;
}

// The game's box art as its icon for Dashboard-Link (icons/<title id>.rgba: 48x48 RGBA, 9216
// bytes - the dashboard reads it like the icons of the other emulators). The same picture as in
// Advance Menu: libretro-thumbnails, by the No-Intro name (the ROM's file name). Once per game
// (not again if it is there; a failed download is tried again next start). Downloaded with
// Windows' own HTTPS (WinHTTP) in a thread of its own - Qt's would need OpenSSL DLLs of a
// matching version ("TLS initialization failed").
#ifdef _WIN32
static bool HttpsGet(const std::wstring& host, const std::wstring& path, QByteArray& out, std::string& err)
{
    HINTERNET s = WinHttpOpen(L"mGBA-Link", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = WinHttpOpen(L"mGBA-Link", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) { err = "WinHttpOpen"; return false; }
    WinHttpSetTimeouts(s, 10000, 10000, 15000, 15000);
    bool ok = false;
    HINTERNET c = WinHttpConnect(s, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    if (r && WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr))
    {
        DWORD status = 0, len = sizeof(status);
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &len, WINHTTP_NO_HEADER_INDEX);
        if (status == 200)
        {
            DWORD avail = 0;
            ok = true;
            while (WinHttpQueryDataAvailable(r, &avail) && avail)
            {
                std::string buf(avail, '\0');
                DWORD got = 0;
                if (!WinHttpReadData(r, buf.data(), avail, &got)) { ok = false; break; }
                out.append(buf.data(), (int)got);
                if (out.size() > 8 * 1024 * 1024) { ok = false; break; }
            }
            if (!ok) err = "reading failed";
        }
        else err = "HTTP " + std::to_string(status);
    }
    else err = "request failed (" + std::to_string(GetLastError()) + ")";
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return ok;
}
#endif

void FetchIcon(u64 tid, const std::string& romBase)
{
#ifdef _WIN32
    // (never destroyed: a download thread may still use them while the program ends)
    static std::mutex& lock = *new std::mutex;
    static std::set<u64>& tried = *new std::set<u64>;
    if (tid == 0 || romBase.empty()) return;
    {
        std::lock_guard<std::mutex> l(lock);
        if (tried.count(tid)) return;
        tried.insert(tid);
    }
    const QString key = QString("%1").arg(tid, 16, 16, QLatin1Char('0')).toUpper();
    const QString dir = OwnDir() + "/icons";
    const QString path = dir + "/" + key + ".rgba";
    if (QFile::exists(path)) return;
    // libretro: &*/:`<>?\|" become _ in file names
    QString name = QString::fromStdString(romBase);
    for (QChar& ch : name)
        if (QString("&*/:`<>?\\|\"").contains(ch)) ch = '_';
    const QString urlPath = "/libretro-thumbnails/Nintendo_-_Game_Boy_Advance/master/Named_Boxarts/" +
                            QString::fromUtf8(QUrl::toPercentEncoding(name + ".png"));
    std::thread([tid, key, dir, path, urlPath, &lock = lock, &tried = tried]() {
        QByteArray data;
        std::string err;
        QImage img;
        if (!HttpsGet(L"raw.githubusercontent.com", urlPath.toStdWString(), data, err) || !img.loadFromData(data) || img.isNull())
        {
            Link::Session::Log("play time: no box art for " + key.toStdString() + " (" + (err.empty() ? "not a picture" : err) + ")");
            std::lock_guard<std::mutex> l(lock);
            tried.erase(tid);
            return;
        }
        // fitted into 48x48, in the middle, the rest transparent
        QImage icon(48, 48, QImage::Format_RGBA8888);
        icon.fill(Qt::transparent);
        const QImage fit = img.scaled(48, 48, Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888);
        {
            QPainter p(&icon);
            p.drawImage((48 - fit.width()) / 2, (48 - fit.height()) / 2, fit);
        }
        QDir().mkpath(dir);
        QFile f(path + ".part");
        if (f.open(QIODevice::WriteOnly))
        {
            for (int y = 0; y < 48; y++) f.write(reinterpret_cast<const char*>(icon.constScanLine(y)), 48 * 4);
            f.close();
            QFile::remove(path);
            QFile::rename(path + ".part", path);
            Link::Session::Log("play time: box art saved as the icon of " + key.toStdString());
        }
    }).detach();
#else
    (void)tid;
    (void)romBase;
#endif
}

void GameStarted(const uint8_t* header, size_t len, const char* baseName)
{
    const std::string base = baseName ? baseName : "";
    // Advance Menu only lists *.gba files: its crc32 is of "<name>.gba"
    const u64 tid = GbaTitleId(header, len, base.empty() ? std::string() : base + ".gba");
    {
        std::lock_guard<std::mutex> g(gameLock);
        loadedCode = ValidCode(header, len)
                         ? (u32)header[0xAC] << 24 | (u32)header[0xAD] << 16 | (u32)header[0xAE] << 8 | (u32)header[0xAF]
                         : 0;
        loadedName = ShownName(base);
        if (loadedName.empty() && header && len >= 0xAC)
        {
            // no file name: the title in the ROM header
            const char* t = reinterpret_cast<const char*>(header + 0xA0);
            loadedName = QString::fromLatin1(t, (int)strnlen(t, 12)).trimmed().toStdString();
        }
        startedMs = NowMs();
        loadedTid = tid;
        loadedGen++;
    }
    if (tid) EnsureThread();
    Wake();
    if (tid && enabled && !base.empty())
        FetchIcon(tid, base);
}

void FrameDone()
{
    const int64_t now = NowMs(), last = lastFrameMs.load();
    if (last <= startedMs.load() || now - last >= kPauseMs) resumedMs = now;
    lastFrameMs = now;
}

void GameEnded()
{
    {
        std::lock_guard<std::mutex> g(gameLock);
        loadedTid = 0;
    }
    Wake();
}

void End()
{
    closed = true;
    {
        std::lock_guard<std::mutex> l(threadLock);
        stop = true;
        Wake();
        if (worker.joinable()) worker.join();
    }
    std::lock_guard<std::mutex> l(sessionLock);
    Close();
}

}
