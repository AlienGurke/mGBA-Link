// mGBA-Link: what mGBA needs from the 3DS link (start-up, buttons, picture).
// Copyright mGBA-Link contributors, GPL-3.0-or-later (see README).

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

#include <QObject>
#include <QString>
#include <QStringList>

namespace Link::Mgba
{

// once at start (UI thread): the link's folder (log, language files) and the language
void Init(const QString& configDir, bool german);

// --- the connection (UI thread; nothing here waits for the 3DS) ---
// connect in the background to `host`; `others`: further addresses tried in turn
void Connect(const QString& host, const QStringList& others = {});
void Disconnect();
// 0 disconnected, 1 connecting, 2 connected
int State();
// the address connected to (or being tried)
QString Host();
// "Look for the 3DS on the network when it does not answer"
void SetFind(bool on);
// the addresses and consoles ("3ds-<id>") known here: a 3DS found on the network among them wins
void SetKnownHosts(const QStringList& hosts, const QStringList& consoles);
// the 3DS was found at another address: `found` is called on the UI thread (`context` alive)
void SetOnHostFound(QObject* context, std::function<void(const QString& host, const QString& console)> found);
// H.264 for the picture on a New 3DS (default on); false: tiles
void SetH264(bool on);
bool H264Available();
// the next message for the user (connected, lost, ...); false: none
bool PopMessage(QString& msg);
// the text of a message key in the current language (LinkLang)
QString Tr(const char* key);
// another game runs (or none)
void GameChanged();
// mGBA closes: disconnect, wait a moment for background work
void Shutdown();

// the 3DS's buttons as GBA keys (bits GBA_KEY_A..GBA_KEY_L; circle pad = D-pad). Emulation
// thread, never blocks. `fastForward`: ZR (or ZL + ZR) held. Returns false when not connected
// or nothing came from the 3DS lately (then keys = 0, fastForward = false).
bool GbaKeys(uint32_t& keys, bool& fastForward);

// the GBA frame for the 3DS (emulation thread, after each frame): at most every 8 ms,
// only while the 3DS wants a picture. `px`: 32 bit, R in the low byte (mGBA's color_t)
// `fastForward`: then at most every 8 ms (more than the WiFi takes); else every frame
void Frame(const uint32_t* px, unsigned width, unsigned height, unsigned stride, uint64_t frame, bool fastForward);

// --- the picture with mGBA's OpenGL renderer ("hwaccelVideo", higher resolution) ---
// The CPU frame buffer stays empty then: the picture is in an OpenGL texture of the painter
// thread, which reads it back at 240x160 for the 3DS (DisplayGL).
// emulation thread, after each frame (instead of Frame): the frame number (and the link's stats)
void FrameGL(uint64_t frame, bool fastForward);
// painter thread: a new frame should be read back now for the 3DS (it wants a picture, a new
// frame was reported by FrameGL; with fast forward at most every 8 ms). `frame`: its number.
// Costs only two atomic loads when nothing is wanted
bool WantsGLFrame(uint64_t& frame);
// painter thread: the frame read back (240x160, stride 240, mGBA's color_t)
void SubmitGLFrame(const uint32_t* px, uint64_t frame);

// --- games started from the 3DS (UI thread unless said otherwise) ---
// regularly: a game picked on the 3DS is prepared (ROM copied once, save fetched, with a
// progress window); returns the ROM to start once it is ready ("" otherwise). `saveDir`:
// mGBA's save folder setting ("" = next to the ROM)
QString SessionTick(QWidget* parent, const QString& saveDir);
// the game picked on the 3DS was started (`game`: ROM name without extension; `localSave`:
// the file mGBA keeps its save in) - its saves go to the 3DS from now on
void SetActiveGame(const QString& game, const QString& localSave);
// another game runs (not from the 3DS): none of its saves go to the 3DS
void ClearActiveGame();
// the save of `game` as mGBA has it in memory (emulation thread: after the game saved and when
// it ends). Only for the game started from the 3DS; written to the 3DS (backup first, checked)
// unless the 3DS has it already
void SaveData(const QString& game, const void* data, size_t len);
// the game started from the 3DS runs: its save in memory must be the one fetched (emulation thread)
void CheckStartSave(const QString& game, const void* data, size_t len);
// a game picked on the 3DS is being prepared (ROM copy, save)
bool Preparing();
// mGBA is the active emulator on the 3DS (gets its buttons)
bool ActiveOn3ds();
// the 3DS hears which game runs here ("" = none); launchDone: the start it asked for is handled
void SendSession(const QString& running, bool launchDone = false);
// tell the 3DS which of its GBA games are on the PC (after a connect)
void RequestOnPcSync();
uint32_t ConnectionCount();
// asked from the 3DS
bool LaunchWaiting();      // a game picked there waits to be prepared
bool TakeStopRequest();
bool TakeResumeRequest();
bool TakeScreenshotRequest();
bool MenuPause();          // its menu is open and its setting says: pause meanwhile
bool StateKnown(); // the 3DS has told its state (lid, menu) on this connection
bool LidClosed();          // closed (awake)
bool FastForwarding();     // ZR (or a double tap) on the 3DS
bool FastForwardMute();    // its setting: no sound while fast forwarding
void SetStatusText(const QString& text);   // the line on the 3DS (in the background)
QString Tr3DS(const char* key);            // a text in the 3DS's language

// --- play time on this PC (Dashboard-Link): %APPDATA%\3DS-Link\activity\pc-<id>\mgba.bin ---
// CoreController (emulation thread, never waits): a GBA game was loaded (`rom`: its ROM from
// byte 0, `baseName`: file name without folder and extension), after each of its frames, and
// when it ends. Only for the window that has the link (player 1).
void PlayGameStarted(const void* rom, size_t romSize, const char* baseName);
void PlayFrame();
void PlayGameEnded();
// menu "Record play time on this PC (for Dashboard-Link)" (on by default; set it at start from
// the saved setting)
void SetPlayTimeEnabled(bool on);
bool PlayTimeEnabled();
// menu "Send play time to the 3DS" (on by default; set it at start from the saved setting)
void SetPlayTimeSend(bool on);
bool PlayTimeSend();
// menu "Open dashboard": writes dashboard.html with all play time inside and opens it in the
// browser; "" when it worked, else the error text to show
QString OpenDashboard();
// menu "Open folder > Play time": the "activity" folder (%APPDATA%\3DS-Link\activity)
QString PlayTimeFolder();

}
