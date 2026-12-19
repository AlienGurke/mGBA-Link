// mGBA-Link: what mGBA needs from the 3DS link (start-up, buttons, picture).
// Copyright mGBA-Link contributors, GPL-3.0-or-later (see README).

#pragma once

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
void Frame(const uint32_t* px, unsigned width, unsigned height, unsigned stride, uint64_t frame);

}
