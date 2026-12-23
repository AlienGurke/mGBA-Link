// mGBA-Link: the "3DS Link" menu of the main window, the settings behind it and the status of
// the 3DS on the PC - the same groups and settings as melonDS-Link and Azahar-Link, without what
// does not apply to GBA games (no bottom screen, no DS clock, no decryption).
// Copyright mGBA-Link contributors, GPL-3.0-or-later (see README).

#include "Window.h"

#include "ConfigController.h"
#include "CoreController.h"
#include "Display.h"
#include "GBAApp.h"
#include "LinkTheme.h"
#include "ShaderSelector.h"
#include "ShortcutController.h"
#include "link/LinkActivity.h"
#include "link/LinkClient.h"
#include "link/LinkDiscord.h"
#include "link/LinkFramePacer.h"

#include <mgba/internal/gba/extra/audio-mixer.h>
#include "link/LinkLang.h"
#include "link/LinkMgba.h"
#include "link/LinkProto.h"
#include "link/LinkRomDialog.h"
#include "link/LinkSession.h"
#include "link/LinkStretch.h"

#ifdef BUILD_SDL
#include "platform/sdl/sdl-audio.h"
#endif
#include <mgba/core/interface.h>

#include <QApplication>
#ifdef Q_OS_WIN
#include <windows.h>
#endif
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QScreen>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

using namespace QGBA;

namespace {

QVariant linkOption(ConfigController* config, const char* key) {
	return config->getQtOption(key, "link");
}

bool linkFlag(ConfigController* config, const char* key, bool def) {
	const QVariant v = config->getQtOption(key, "link");
	return v.isNull() ? def : v.toBool();
}

int linkInt(ConfigController* config, const char* key, int def) {
	const QVariant v = config->getQtOption(key, "link");
	bool ok = false;
	const int n = v.toInt(&ok);
	return ok ? n : def;
}

// which messages mGBA-Link shows (all by default; errors always)
struct NoteSetting {
	Link::Note note;
	const char* cfg;
	const char* key;
};
const NoteSetting kNotes[] = {
	{Link::Note::Connection, "noteConnection", "notes.connection"},
	{Link::Note::Save, "noteSave", "notes.save"},
	{Link::Note::Rom, "noteRom", "notes.rom"},
	{Link::Note::Screenshot, "noteScreenshot", "notes.screenshot"},
	{Link::Note::Pause, "notePause", "notes.pause"},
	{Link::Note::Battery, "noteBattery", "notes.battery"},
};

// 3DS battery and WiFi on the PC: 0 off, 1 always (in the title bar), 3..7 briefly every 5..60 min
const int kStatusMinutes[] = {5, 10, 20, 30, 60};

}

void Window::linkNote(Link::Note kind, const QString& msg) {
	if (Link::NoteShown(kind)) {
		linkShowMessage(msg);
	}
}

// the saved 3DS: name + address ("name|ip;name|ip")
QList<QPair<QString, QString>> Window::linkSaved3DS() const {
	QList<QPair<QString, QString>> out;
	for (const QString& e : linkOption(m_config, "saved3ds").toString().split(';', Qt::SkipEmptyParts)) {
		const int bar = e.lastIndexOf('|');
		const QString ip = (bar >= 0 ? e.mid(bar + 1) : e).trimmed();
		if (!ip.isEmpty()) {
			out.append({bar >= 0 ? e.left(bar) : QString(), ip});
		}
	}
	return out;
}

void Window::linkEditSaved3DS() {
	QDialog dlg(this);
	dlg.setWindowTitle(Link::Tr("saved.title"));
	auto* layout = new QVBoxLayout(&dlg);
	auto* intro = new QLabel(Link::Tr("saved.intro"), &dlg);
	intro->setWordWrap(true);
	layout->addWidget(intro);
	auto* table = new QTableWidget(0, 2, &dlg);
	table->setHorizontalHeaderLabels({Link::Tr("saved.name"), Link::Tr("saved.ip")});
	table->horizontalHeader()->setStretchLastSection(true);
	table->verticalHeader()->setVisible(false);
	for (const auto& e : linkSaved3DS()) {
		const int r = table->rowCount();
		table->insertRow(r);
		table->setItem(r, 0, new QTableWidgetItem(e.first));
		table->setItem(r, 1, new QTableWidgetItem(e.second));
	}
	layout->addWidget(table);
	auto* rowButtons = new QDialogButtonBox(&dlg);
	QPushButton* add = rowButtons->addButton(Link::Tr("saved.add"), QDialogButtonBox::ActionRole);
	QPushButton* remove = rowButtons->addButton(Link::Tr("saved.remove"), QDialogButtonBox::ActionRole);
	layout->addWidget(rowButtons);
	auto* okCancel = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
	layout->addWidget(okCancel);
	connect(add, &QPushButton::clicked, &dlg, [table]() {
		const int r = table->rowCount();
		table->insertRow(r);
		table->setItem(r, 0, new QTableWidgetItem(QString()));
		table->setItem(r, 1, new QTableWidgetItem(QString()));
		table->editItem(table->item(r, 0));
	});
	connect(remove, &QPushButton::clicked, &dlg, [table]() {
		if (table->currentRow() >= 0) {
			table->removeRow(table->currentRow());
		}
	});
	connect(okCancel, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	connect(okCancel, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	dlg.resize(460, 300);
	if (dlg.exec() != QDialog::Accepted) {
		return;
	}
	QStringList list;
	for (int r = 0; r < table->rowCount(); ++r) {
		QString name = table->item(r, 0) ? table->item(r, 0)->text().trimmed() : QString();
		const QString ip = table->item(r, 1) ? table->item(r, 1)->text().trimmed() : QString();
		name.remove('|');
		name.remove(';');
		if (!ip.isEmpty()) {
			list << name + '|' + ip;
		}
	}
	m_config->setQtOption("saved3ds", list.join(';'), "link");
	Link::Mgba::SetKnownHosts(linkKnownHosts(), linkKnownConsoles());
}

// the addresses to try on start: the saved 3DS in turn if they are used (the one that worked last
// first), else the last address
QStringList Window::linkStartHosts() const {
	QStringList list;
	const QString last = linkOption(m_config, "host").toString();
	if (linkFlag(m_config, "useSaved", false)) {
		for (const auto& e : linkSaved3DS()) {
			list << e.second;
		}
		const int i = list.indexOf(last);
		if (i > 0) {
			list.move(i, 0);
		}
	}
	if (list.isEmpty() && !last.isEmpty()) {
		list << last;
	}
	return list;
}

void Window::linkApplySettings() {
	Link::Client& c = Link::Get();
	c.optionFind = linkFlag(m_config, "find3ds", false);
	c.optionH264 = linkFlag(m_config, "h264", true);
	c.topQuality = std::clamp(linkInt(m_config, "quality", 1), 0, 2);
	c.wifiPrio = std::clamp(linkInt(m_config, "wifiPrio", 0), 0, 2);
	Link::Session::backupKeep = std::max(1, linkInt(m_config, "backupKeep", 3));
	Link::Session::backupDays = std::max(0, linkInt(m_config, "backupDays", 7));
	Link::Session::SetLogging(linkFlag(m_config, "log", true));
	for (const NoteSetting& n : kNotes) {
		Link::SetNoteShown(n.note, linkFlag(m_config, n.cfg, true));
	}
	Link::Mgba::SetPlayTimeEnabled(linkFlag(m_config, "playtime", true));
	Link::Mgba::SetPlayTimeSend(linkFlag(m_config, "playtimeSend", true));
	m_linkPauseOnLoss = linkFlag(m_config, "pauseOnLoss", true);
	m_linkPauseOnLid = linkFlag(m_config, "pauseOnLid", true);
	m_linkStatusMode = std::clamp(linkInt(m_config, "statusMode", 0), 0, 8);
	m_linkStatusBigOnly = linkFlag(m_config, "statusBigOnly", false);
	m_linkBlackout = linkFlag(m_config, "blackout", true);
	Link::FramePacer::SetEnabled(linkFlag(m_config, "framePacer", true));
	Link::Session::SetRomCacheDir(m_config->getQtOption("romDir", "link").toString().toStdString());
	GBAAudioMixerSetHQ(linkFlag(m_config, "hqSound", true));
#ifdef BUILD_SDL
	mSDLAudioSetStretcher(Link::Stretch::Run);
	mSDLAudioPreferDirectSound(linkFlag(m_config, "directSound", false));
#endif
	m_linkJumpHours = std::clamp(linkInt(m_config, "timeJumpDays", 0) * 24 + linkInt(m_config, "timeJumpHours", 0), -kMaxJumpHours, kMaxJumpHours);
	mRTCSetTimeJump((int64_t) m_linkJumpHours * 3600);
	c.timeJump = (int64_t) m_linkJumpHours * 3600;
#ifdef USE_DISCORD_RPC
	{
		// (mGBA's own application at Discord and its logo there)
		static bool discordInit = false;
		if (!discordInit) {
			discordInit = true;
			Link::Discord::Init("554440738952183828", "mgba", "mGBA");
		}
		Link::Discord::Options d;
		d.on = linkFlag(m_config, "discord", false);
		d.showGame = linkFlag(m_config, "discordGame", true);
		d.onlyGame = linkFlag(m_config, "discordOnlyGame", true);
		d.hideIdle = linkFlag(m_config, "discordHideIdle", false);
		d.cover = linkFlag(m_config, "discordCover", true);
		d.icon = linkFlag(m_config, "discordIcon", false);
		Link::Discord::SetOptions(d);
	}
#endif
	m_linkStatusBattery = linkFlag(m_config, "statusBattery", true);
	m_linkStatusWifi = linkFlag(m_config, "statusWifi", true);
	m_linkStatusFf = linkFlag(m_config, "statusFf", false);
	// how the data connection sends (the WiFi test finds the best for this 3DS; until then the
	// best on average in melonDS-Link's tests)
	LinkTuning t = {};
	t.sndbuf = (uint32_t) std::max(0, linkInt(m_config, "sendBuf", 0));
	t.piece = (uint32_t) std::max(0, linkInt(m_config, "sendPiece", 0));
	t.sleepUs = (uint32_t) std::max(0, linkInt(m_config, "sendPauseUs", 0));
	if (t.sndbuf) {
		t.flags = LINK_TUNE_SET | (linkInt(m_config, "sendBlocking", 0) ? LINK_TUNE_BLOCKING : 0);
	} else {
		t.sndbuf = 262144;
		t.piece = 262144;
		t.sleepUs = 500;
		t.flags = LINK_TUNE_SET | LINK_TUNE_BLOCKING;
	}
	c.SetDefaultTuning(t);
}

void Window::linkBuildMenu() {
	m_actions.addMenu(QStringLiteral("3DS Link"), "link");
	m_linkActionKeys.clear();
	m_linkMenuKeys.clear();
	m_linkRelabel.clear();
	if (m_playerId != 0) {
		m_actions.addAction(Link::Tr("menu.help"), "linkHelp", [this]() { LinkTheme::showHelp(this); }, "link");
		return;
	}

	// small helpers: every text is kept with its key, so a change of language relabels it
	auto action = [this](const char* key, const QString& id, Action::Function fn, const QString& menu) {
		Action* a = m_actions.addAction(Link::Tr(key), id, fn, menu);
		m_linkActionKeys.append({id, key});
		return a;
	};
	auto toggle = [this](const char* key, const QString& id, bool on, Action::BooleanFunction fn, const QString& menu) {
		Action* a = m_actions.addBooleanAction(Link::Tr(key), id, fn, menu);
		a->setActive(on);
		m_linkActionKeys.append({id, key});
		return a;
	};
	auto submenu = [this](const char* key, const QString& id, const QString& parent) {
		m_actions.addMenu(Link::Tr(key), id, parent);
		m_linkMenuKeys.append({id, key});
	};
	// one of several (radio): the chosen one active, the others not
	auto choice = [this](const QString& menu, const QString& idPrefix, const QList<QPair<const char*, int>>& items,
	                     int current, std::function<void(int)> chosen) {
		QStringList ids;
		for (const auto& item : items) {
			ids << QString("%1.%2").arg(idPrefix).arg(item.second);
		}
		for (int i = 0; i < items.size(); ++i) {
			const int value = items[i].second;
			const QString id = ids[i];
			m_actions.addAction(Link::Tr(items[i].first), id, [this, ids, id, value, chosen]() {
				for (const QString& other : ids) {
					if (Action* o = m_actions.getAction(other)) {
						o->setActive(other == id);
					}
				}
				chosen(value);
			}, menu);
			m_linkActionKeys.append({id, items[i].first});
		}
		for (int i = 0; i < items.size(); ++i) {
			if (Action* a = m_actions.getAction(ids[i])) {
				a->setExclusive();
				a->setActive(items[i].second == current);
			}
		}
	};

	action("menu.connect", "linkConnect", [this]() { linkConnect(); }, "link");
	Action* disconnect = action("menu.disconnect", "linkDisconnect", [this]() {
		if (Link::Mgba::State() != 0) {
			Link::Mgba::Disconnect();
			linkNote(Link::Note::Connection, Link::Tr("connect.disconnected"));
		}
	}, "link");
	disconnect->setEnabled(false);
	m_actions.addSeparator("link");

	// the GBA games of the 3DS: copy ahead, delete from the PC, backups
	action("menu.roms", "linkRoms", [this]() { LinkRomDialog::openDlg(this); }, "link");
	// the folders (as in melonDS-Link and Azahar-Link)
	submenu("menu.folders", "linkFolders", "link");
	auto folder = [&](const char* key, const QString& id, std::function<std::string()> dir) {
		action(key, id, [dir]() {
			const QString d = QString::fromStdString(dir());
			QDir().mkpath(d);
			QDesktopServices::openUrl(QUrl::fromLocalFile(d));
		}, "linkFolders");
	};
	folder("menu.folder.backups", "linkFolderBackups", []() { return Link::Session::BaseDir() + "/Backups"; });
	folder("menu.folder.roms", "linkFolderRoms", []() { return Link::Session::RomCacheDir(); });
	folder("menu.folder.screenshots", "linkFolderShots", [this]() {
		const QString dir = m_config->getOption("screenshotPath");
		return dir.isEmpty() ? Link::Session::ScreenshotDir() : dir.toStdString();
	});
	folder("menu.folder.debug", "linkFolderDebug", []() { return Link::Session::DebugDir(); });
	folder("menu.folder.playtime", "linkFolderPlay", []() { return Link::Mgba::PlayTimeFolder().toStdString(); });
	m_actions.addSeparator("linkFolders");
	action("menu.folder.choose", "linkFolderChoose", [this]() { linkChooseRomFolder(); }, "linkFolders");

	// the settings, in groups (the same groups as in melonDS-Link and Azahar-Link)
	m_actions.addSeparator("link");
	submenu("menu.connection", "linkConn", "link");
	toggle("menu.autoconnect", "linkAutoconnect", linkFlag(m_config, "autoconnect", true), [this](bool on) {
		m_config->setQtOption("autoconnect", on, "link");
	}, "linkConn");
	toggle("menu.usesaved", "linkUseSaved", linkFlag(m_config, "useSaved", false), [this](bool on) {
		m_config->setQtOption("useSaved", on, "link");
		Link::Mgba::SetKnownHosts(linkKnownHosts(), linkKnownConsoles());
	}, "linkConn");
	action("menu.editsaved", "linkEditSaved", [this]() { linkEditSaved3DS(); }, "linkConn");
	toggle("menu.find3ds", "linkFind3ds", linkFlag(m_config, "find3ds", false), [this](bool on) {
		Link::Get().optionFind = on;
		m_config->setQtOption("find3ds", on, "link");
	}, "linkConn");
	toggle("menu.pauseonloss", "linkPauseLoss", m_linkPauseOnLoss, [this](bool on) {
		m_linkPauseOnLoss = on;
		m_config->setQtOption("pauseOnLoss", on, "link");
	}, "linkConn");
	toggle("menu.pauseonlid", "linkPauseLid", m_linkPauseOnLid, [this](bool on) {
		m_linkPauseOnLid = on;
		m_config->setQtOption("pauseOnLid", on, "link");
	}, "linkConn");

	// the game's clock: a time jump (berries, tides... - as in melonDS-Link, without "remove the
	// lock": GBA games have none)
	submenu("menu.clock", "linkClock", "link");
	action("clock.none", "linkClockInfo", []() {}, "linkClock")->setEnabled(false);
	m_actions.addSeparator("linkClock");
	action("clock.fwd", "linkClockFwd", [this]() { linkSetJump(m_linkJumpHours + 24); }, "linkClock");
	action("clock.back", "linkClockBack", [this]() { linkSetJump(m_linkJumpHours - 24); }, "linkClock");
	action("clock.fwdh", "linkClockFwdH", [this]() { linkSetJump(m_linkJumpHours + 1); }, "linkClock");
	action("clock.backh", "linkClockBackH", [this]() { linkSetJump(m_linkJumpHours - 1); }, "linkClock");
	action("clock.set", "linkClockSet", [this]() {
		bool ok = false;
		const int d = QInputDialog::getInt(this, Link::Tr("menu.clock"), Link::Tr("clock.set.ask"), m_linkJumpHours / 24, -3650, 3650, 1, &ok);
		if (ok) {
			linkSetJump(d * 24);
		}
	}, "linkClock");
	action("clock.sethour", "linkClockSetHour", [this]() {
		bool ok = false;
		const int h = QInputDialog::getInt(this, Link::Tr("menu.clock"), Link::Tr("clock.sethour.ask"), linkGameTime().time().hour(), 0, 23, 1, &ok);
		if (ok) {
			linkSetJump(m_linkJumpHours + (h - linkGameTime().time().hour() + 24) % 24);
		}
	}, "linkClock");
	action("clock.reset", "linkClockReset", [this]() { linkSetJump(0); }, "linkClock");
	m_linkRelabel.append([this]() {
		if (Action* a = m_actions.getAction("linkClockInfo")) {
			a->setVisibleName(m_linkJumpHours == 0 ? Link::Tr("clock.none") : Link::Tr("clock.info").arg(linkJumpText(m_linkJumpHours)));
		}
		if (Action* a = m_actions.getAction("linkClockReset")) {
			a->setEnabled(m_linkJumpHours != 0);
		}
	});

	// the picture on the 3DS
	submenu("menu.video", "linkVideo", "link");
	submenu("menu.video.method", "linkVideoMethod", "linkVideo");
	choice("linkVideoMethod", "linkVideoH264", {{"menu.video.h264", 1}, {"menu.video.tiles", 0}},
	       Link::Get().optionH264 ? 1 : 0, [this](int v) {
		Link::Get().optionH264 = v != 0;
		m_config->setQtOption("h264", v != 0, "link");
	});
	if (!Link::Client::H264Available()) {
		if (Action* a = m_actions.getAction("linkVideoH264.1")) {
			a->setEnabled(false);
		}
	}
	submenu("menu.video.quality", "linkVideoQuality", "linkVideo");
	choice("linkVideoQuality", "linkVideoQ", {{"menu.video.quality.0", 0}, {"menu.video.quality.1", 1}, {"menu.video.quality.2", 2}},
	       Link::Get().topQuality, [this](int q) {
		Link::Get().topQuality = q;
		m_config->setQtOption("quality", q, "link");
	});
	m_actions.addSeparator("linkVideo");
	submenu("menu.video.prio", "linkVideoPrio", "linkVideo");
	choice("linkVideoPrio", "linkVideoP", {{"menu.video.prio.video", 0}, {"menu.video.prio.background", 1}, {"menu.video.prio.normal", 2}},
	       Link::Get().wifiPrio, [this](int p) {
		Link::Get().wifiPrio = p;
		m_config->setQtOption("wifiPrio", p, "link");
	});

	// the picture on the PC: a pixel-art filter, 3DS battery and WiFi
	submenu("menu.pc", "linkPc", "link");
	submenu("menu.filter", "linkFilter", "linkPc");
	choice("linkFilter", "linkFilterMode", {{"menu.filter.off", 0}, {"menu.filter.mmpx", 1}, {"menu.filter.xbrz", 2}},
	       linkFilterNow(), [this](int f) { linkSetFilter(f); });
	submenu("menu.status", "linkStatus", "linkPc");
	{
		QList<QPair<const char*, int>> modes = {{"status.mode.off", 0}, {"status.mode.always", 1},
		                                        {"status.mode.moving", 2}, {"status.mode.wander", 8}};
		for (int i = 0; i < 5; ++i) {
			modes.append({"status.mode.every", 3 + i});
		}
		choice("linkStatus", "linkStatusMode", modes, m_linkStatusMode, [this](int m) {
			m_linkStatusMode = m;
			m_linkStatusShownMs = 0;
			m_config->setQtOption("statusMode", m, "link");
		});
		// "every %1 minutes": the number in each one
		m_linkRelabel.append([this]() {
			for (int i = 0; i < 5; ++i) {
				if (Action* a = m_actions.getAction(QString("linkStatusMode.%1").arg(3 + i))) {
					a->setVisibleName(Link::Tr("status.mode.every").arg(kStatusMinutes[i]));
				}
			}
		});
		m_actions.addSeparator("linkStatus");
		toggle("status.show.battery", "linkStatusBattery", m_linkStatusBattery, [this](bool on) {
			m_linkStatusBattery = on;
			m_config->setQtOption("statusBattery", on, "link");
		}, "linkStatus");
		toggle("status.show.wifi", "linkStatusWifi", m_linkStatusWifi, [this](bool on) {
			m_linkStatusWifi = on;
			m_config->setQtOption("statusWifi", on, "link");
		}, "linkStatus");
		toggle("status.ff", "linkStatusFf", m_linkStatusFf, [this](bool on) {
			m_linkStatusFf = on;
			m_config->setQtOption("statusFf", on, "link");
		}, "linkStatus");
		toggle("status.bigonly", "linkStatusBig", m_linkStatusBigOnly, [this](bool on) {
			m_linkStatusBigOnly = on;
			m_config->setQtOption("statusBigOnly", on, "link");
		}, "linkStatus");
	}
	// the sound on the PC: HQ sound for games with the MP2K engine (src/gba/extra/audio-mixer.c)
	toggle("menu.hqsound", "linkHqSound", GBAAudioMixerHQ(), [this](bool on) {
		GBAAudioMixerSetHQ(on);
		m_config->setQtOption("hqSound", on, "link");
	}, "linkPc");
#if defined(BUILD_SDL) && defined(Q_OS_WIN)
	submenu("menu.output", "linkOutput", "linkPc");
	choice("linkOutput", "linkOutputMode", {{"menu.output.wasapi", 0}, {"menu.output.directsound", 1}},
	       linkFlag(m_config, "directSound", false) ? 1 : 0, [this](int v) {
		m_config->setQtOption("directSound", v == 1, "link");
		mSDLAudioPreferDirectSound(v == 1);
		reloadAudioDriver();
	});
#endif
	toggle("menu.pacer", "linkPacer", Link::FramePacer::Enabled(), [this](bool on) {
		Link::FramePacer::SetEnabled(on);
		m_config->setQtOption("framePacer", on, "link");
		changeRenderer();
	}, "linkPc");
	toggle("menu.novrr", "linkNoVrr", linkFullScreenNoVrr(), [this](bool on) {
		m_config->setQtOption("fullscreenNoVrr", on, "link");
		if (isFullScreen()) {
			// takes effect at once: full screen again with / without the border
			exitFullScreen();
			enterFullScreen();
		}
	}, "linkPc");
	toggle("menu.blackout", "linkBlackout", m_linkBlackout, [this](bool on) {
		m_linkBlackout = on;
		m_config->setQtOption("blackout", on, "link");
	}, "linkPc");

	// save backups: how many of the newest, and for how many days played the first one
	submenu("menu.saves", "linkSaves", "link");
	m_actions.addAction(QString(), "linkBackupKeep", [this]() {
		bool ok = false;
		const int n = QInputDialog::getInt(this, Link::Tr("menu.backups.title"), Link::Tr("menu.backupkeep.ask"),
		                                   Link::Session::backupKeep.load(), 1, 1000, 1, &ok);
		if (!ok) {
			return;
		}
		Link::Session::backupKeep = n;
		m_config->setQtOption("backupKeep", n, "link");
		linkRetranslate();
	}, "linkSaves");
	m_actions.addAction(QString(), "linkBackupDays", [this]() {
		bool ok = false;
		const int n = QInputDialog::getInt(this, Link::Tr("menu.backups.title"), Link::Tr("menu.backupdays.ask"),
		                                   Link::Session::backupDays.load(), 0, 3650, 1, &ok);
		if (!ok) {
			return;
		}
		Link::Session::backupDays = n;
		m_config->setQtOption("backupDays", n, "link");
		linkRetranslate();
	}, "linkSaves");
	m_linkRelabel.append([this]() {
		if (Action* a = m_actions.getAction("linkBackupKeep")) {
			a->setVisibleName(Link::Tr("menu.backupkeep").arg(Link::Session::backupKeep.load()));
		}
		if (Action* a = m_actions.getAction("linkBackupDays")) {
			a->setVisibleName(Link::Tr("menu.backupdays").arg(Link::Session::backupDays.load()));
		}
	});

	// play time on this PC, for Dashboard-Link (as in melonDS-Link and Azahar-Link)
	submenu("menu.playtime", "linkPlay", "link");
	action("menu.playtime.dashboard", "linkDashboard", [this]() {
		const QString err = Link::Mgba::OpenDashboard();
		if (!err.isEmpty()) {
			QMessageBox::warning(this, Link::Tr("menu.playtime.dashboard"), err);
		}
	}, "linkPlay");
	m_actions.addSeparator("linkPlay");
	toggle("menu.playtime.on", "linkPlayOn", Link::Mgba::PlayTimeEnabled(), [this](bool on) {
		Link::Mgba::SetPlayTimeEnabled(on);
		m_config->setQtOption("playtime", on, "link");
	}, "linkPlay");
	toggle("menu.playtime.send", "linkPlaySend", Link::Mgba::PlayTimeSend(), [this](bool on) {
		Link::Mgba::SetPlayTimeSend(on);
		m_config->setQtOption("playtimeSend", on, "link");
	}, "linkPlay");

#ifdef USE_DISCORD_RPC
	// the Discord status (the same settings as in Azahar-Link)
	submenu("menu.discord", "linkDiscord", "link");
	{
		auto discord = [&](const char* key, const QString& id, const char* cfg, bool now, bool Link::Discord::Options::*field) {
			toggle(key, id, now, [this, cfg, field](bool on) {
				Link::Discord::Options d = Link::Discord::GetOptions();
				d.*field = on;
				Link::Discord::SetOptions(d);
				m_config->setQtOption(cfg, on, "link");
			}, "linkDiscord");
		};
		using O = Link::Discord::Options;
		const O d = Link::Discord::GetOptions();
		discord("discord.on", "linkDiscordOn", "discord", d.on, &O::on);
		m_actions.addSeparator("linkDiscord");
		discord("discord.game", "linkDiscordGame", "discordGame", d.showGame, &O::showGame);
		discord("discord.only", "linkDiscordOnly", "discordOnlyGame", d.onlyGame, &O::onlyGame);
		discord("discord.cover", "linkDiscordCover", "discordCover", d.cover, &O::cover);
		discord("discord.icon", "linkDiscordIcon", "discordIcon", d.icon, &O::icon);
		discord("discord.idle", "linkDiscordIdle", "discordHideIdle", d.hideIdle, &O::hideIdle);
	}
#endif

	// which messages mGBA-Link shows
	submenu("menu.notes", "linkNotes", "link");
	for (const NoteSetting& n : kNotes) {
		const Link::Note note = n.note;
		const char* cfg = n.cfg;
		toggle(n.key, QString("linkNote.%1").arg(cfg), Link::NoteShown(note), [this, note, cfg](bool on) {
			Link::SetNoteShown(note, on);
			m_config->setQtOption(cfg, on, "link");
		}, "linkNotes");
	}

	m_actions.addSeparator("link");
	// the language of everything that belongs to 3DS Link (the texts sent to the 3DS too)
	submenu("menu.language", "linkLang", "link");
	{
		const auto langs = Link::Languages();
		QStringList ids;
		for (size_t i = 0; i < langs.size(); ++i) {
			ids << QString("linkLang.%1").arg(QString::fromStdString(langs[i].first));
		}
		for (size_t i = 0; i < langs.size(); ++i) {
			const std::string code = langs[i].first;
			const QString id = ids[(int) i];
			m_actions.addAction(langs[i].second, id, [this, ids, id, code]() {
				for (const QString& other : ids) {
					if (Action* o = m_actions.getAction(other)) {
						o->setActive(other == id);
					}
				}
				Link::SetLanguage(code);
				m_config->setQtOption("language", QString::fromStdString(code), "link");
				linkRetranslate();
			}, "linkLang");
		}
		for (size_t i = 0; i < langs.size(); ++i) {
			if (Action* a = m_actions.getAction(ids[(int) i])) {
				a->setExclusive();
				a->setActive(langs[i].first == Link::Language());
			}
		}
	}

	submenu("menu.debug", "linkDebug", "link");
	toggle("menu.log", "linkLog", Link::Session::Logging(), [this](bool on) {
		Link::Session::SetLogging(on);
		m_config->setQtOption("log", on, "link");
	}, "linkDebug");
	m_actions.addSeparator("linkDebug");
	action("menu.speedtest", "linkSpeedTest", [this]() { linkSpeedTest(); }, "linkDebug");
	action("menu.sdtest", "linkSdTest", [this]() { linkSdTest(); }, "linkDebug");

	m_actions.addSeparator("link");
	action("menu.help", "linkHelp", [this]() { LinkTheme::showHelp(this); }, "link");
	linkRetranslate(false);
}

void Window::linkRetranslate(bool rebuild) {
	for (const auto& a : m_linkActionKeys) {
		if (Action* act = m_actions.getAction(a.first)) {
			act->setVisibleName(Link::Tr(a.second));
		}
	}
	for (const auto& m : m_linkMenuKeys) {
		m_actions.renameMenu(m.first, Link::Tr(m.second));
	}
	for (const auto& relabel : m_linkRelabel) {
		relabel();
	}
	m_linkLastState = -1;   // (the connect entry: its text follows in the next tick)
	if (rebuild) {
		m_actions.rebuildMenu(menuBar(), this, *m_shortcutController);
		linkTick();
	}
}

void Window::linkSpeedTest() {
	if (Link::Get().GetState() != Link::State::Connected) {
		QMessageBox::information(this, QStringLiteral("mGBA-Link"), Link::Tr("connect.first"));
		return;
	}
	if (QMessageBox::question(this, QStringLiteral("mGBA-Link"), Link::Tr("test.askspeed")) != QMessageBox::Yes) {
		return;
	}
	linkShowMessage(Link::Tr("test.speedrunning"));
	QPointer<Window> self(this);
	Link::Background([self]() {
		struct Cfg {
			uint32_t buf, piece, sleep;
			bool block;
		};
		// non-blocking vs. blocking sends, as in melonDS-Link
		const std::vector<Cfg> cfgs = {
			{32768, 65536, 500, false}, {262144, 65536, 500, false},
			{32768, 65536, 500, true}, {65536, 65536, 500, true}, {131072, 65536, 500, true},
			{262144, 65536, 500, true}, {262144, 262144, 500, true}, {32768, 16384, 500, true},
		};
		QString table;
		Link::Session::Log("WLAN-Test gestartet");
		double bestRate = 0;
		Cfg best = cfgs[0];
		for (const Cfg& c : cfgs) {
			if (Link::Get().GetState() != Link::State::Connected) {
				break;
			}
			LinkTuning t = {};
			t.megabytes = 8;
			t.sndbuf = c.buf;
			t.piece = c.piece;
			t.sleepUs = c.sleep;
			t.flags = LINK_TUNE_SET | (c.block ? LINK_TUNE_BLOCKING : 0);
			double rate = 0;
			const bool ok = Link::Get().SpeedTest(t, rate);
			const std::string line = Link::Tr("test.speedline")
			    .arg(Link::Tr(c.block ? "test.blocking" : "test.polling"), -12)
			    .arg(c.buf / 1024, 3).arg(c.piece / 1024, 3)
			    .arg(ok ? QString::number((int) (rate / 1024)) + " KB/s" : Link::Tr("test.error")).toStdString();
			table += QString::fromStdString(line) + "\n";
			Link::Session::Log(std::string("  ") + line);
			Link::Get().PostMessage(std::string("3DS Link: ") + line);
			if (ok && rate > bestRate) {
				bestRate = rate;
				best = c;
			}
		}
		QString text;
		if (bestRate > 0) {
			LinkTuning t = {};
			t.sndbuf = best.buf;
			t.piece = best.piece;
			t.sleepUs = best.sleep;
			t.flags = LINK_TUNE_SET | (best.block ? LINK_TUNE_BLOCKING : 0);
			Link::Get().SetTuning(t);
			Link::Get().SetDefaultTuning(t);
			const QString sum = Link::Tr("test.best")
			    .arg(Link::Tr(best.block ? "test.blocking" : "test.polling"))
			    .arg(best.buf / 1024).arg(best.piece / 1024).arg((int) (bestRate / 1024));
			Link::Session::Log(sum.toStdString());
			text = Link::Tr("test.results") + "\n\n" + table + "\n" + sum + "\n\n" + Link::Tr("test.vary");
			QMetaObject::invokeMethod(qApp, [self, best]() {
				if (!self) {
					return;
				}
				self->m_config->setQtOption("sendBuf", (int) best.buf, "link");
				self->m_config->setQtOption("sendPiece", (int) best.piece, "link");
				self->m_config->setQtOption("sendPauseUs", (int) best.sleep, "link");
				self->m_config->setQtOption("sendBlocking", best.block ? 1 : 0, "link");
			}, Qt::QueuedConnection);
		} else {
			text = Link::Tr("test.failed");
		}
		QMetaObject::invokeMethod(qApp, [self, text]() {
			if (!self) {
				return;
			}
			QMessageBox box(QMessageBox::Information, QStringLiteral("mGBA-Link"), text, QMessageBox::Ok, self);
			box.setStyleSheet("QLabel{font-family: Consolas, monospace;}");
			box.exec();
		}, Qt::QueuedConnection);
	});
}

void Window::linkSdTest() {
	if (Link::Get().GetState() != Link::State::Connected) {
		QMessageBox::information(this, QStringLiteral("mGBA-Link"), Link::Tr("connect.first"));
		return;
	}
	linkShowMessage(Link::Tr("test.sdrunning"));
	QPointer<Window> self(this);
	Link::Background([self]() {
		uint16_t status = 0;
		std::vector<uint8_t> out;
		const bool ok = Link::Get().Request(LINK_CMD_SDTEST, nullptr, 0, status, &out) && status == LINK_OK;
		const std::string res = ok ? std::string(out.begin(), out.end()) : Link::TrS("test.failed");
		Link::Session::Log("SD-Test: " + res);
		QString text = QString::fromStdString(res);
		text.replace(": ", ":\n").replace(", ", "\n");
		QMetaObject::invokeMethod(qApp, [self, text]() {
			if (self) {
				QMessageBox::information(self, Link::Tr("test.sdtitle"), text + "\n\n" + Link::Tr("test.inlog"));
			}
		}, Qt::QueuedConnection);
	});
}

// "3DS: battery 80 %, WiFi good" (what is switched on of the two; "" = nothing known)
QString Window::linkStatusText() const {
	if (Link::Mgba::State() != 2) {
		return QString();
	}
	const auto cs = Link::Get().GetConsoleState();
	if (!cs.known) {
		return QString();
	}
	QStringList parts;
	if (m_linkStatusBattery && cs.battery >= 0) {
		QString b = QString("%1 %").arg(cs.battery);
		if (cs.charging) {
			b += " " + Link::Tr("status.charging");
		}
		parts << Link::Tr("status.battery").arg(b);
	}
	if (m_linkStatusWifi && cs.wifi >= 0) {
		static const char* keys[] = {"status.wifi0", "status.wifi1", "status.wifi2", "status.wifi3"};
		parts << Link::Tr("status.wifi").arg(Link::Tr(keys[std::clamp(cs.wifi, 0, 3)]));
	}
	// one under the other, right-aligned at the top right (as in melonDS-Link)
	return parts.join("\n");
}

// another folder for the ROMs of the 3DS (and the saves next to them). The files there move
// along if wanted: each one copied, checked (same size and content) and only then removed -
// a save that is already in the new folder with other content is never overwritten (both
// stay, and it says so)
void Window::linkChooseRomFolder() {
	if (m_controller || Link::Mgba::Preparing() || Link::Mgba::LaunchWaiting()) {
		QMessageBox::information(this, Link::Tr("menu.folder.choose"), Link::Tr("romdir.running"));
		return;
	}
	const QString oldDir = QString::fromStdString(Link::Session::RomCacheDir());
	QString dir = QFileDialog::getExistingDirectory(this, Link::Tr("menu.folder.choose"), oldDir);
	if (dir.isEmpty()) {
		return;
	}
	dir = QDir::cleanPath(dir);
	if (QDir(dir) == QDir(oldDir)) {
		return;
	}
	const QStringList files = QDir(oldDir).entryList(QDir::Files);
	bool move = false;
	if (!files.isEmpty()) {
		const auto answer = QMessageBox::question(this, Link::Tr("menu.folder.choose"),
		                                          Link::Tr("romdir.move").arg(files.size()).arg(QDir::toNativeSeparators(dir)),
		                                          QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes);
		if (answer == QMessageBox::Cancel) {
			return;
		}
		move = answer == QMessageBox::Yes;
	}
	QDir().mkpath(dir);
	QStringList kept;
	// no ROM copy from the 3DS meanwhile (it would write into the folder being moved)
	if (!Link::Session::Get().LockRomCopies()) {
		QMessageBox::information(this, Link::Tr("menu.folder.choose"), Link::Tr("romdir.running"));
		return;
	}
	if (m_controller || Link::Mgba::Preparing() || Link::Mgba::LaunchWaiting()) {
		// (started from the 3DS while the questions were open)
		Link::Session::Get().UnlockRomCopies();
		QMessageBox::information(this, Link::Tr("menu.folder.choose"), Link::Tr("romdir.running"));
		return;
	}
	if (move) {
		auto sameContent = [](const QString& a, const QString& b) {
			QFile fa(a), fb(b);
			if (!fa.open(QIODevice::ReadOnly) || !fb.open(QIODevice::ReadOnly) || fa.size() != fb.size()) {
				return false;
			}
			while (!fa.atEnd()) {
				if (fa.read(1 << 20) != fb.read(1 << 20)) {
					return false;
				}
			}
			return true;
		};
		for (const QString& name : files) {
			const QString from = oldDir + "/" + name, to = dir + "/" + name;
			if (name.endsWith(".part")) {
				kept.append(name);   // (a copy that did not finish: not moved)
				continue;
			}
			if (QFile::exists(to)) {
				if (!sameContent(from, to) || !QFile::remove(from)) {
					kept.append(name);   // both stay
				}
				continue;
			}
			if (QFile::copy(from, to) && sameContent(from, to)) {
				if (!QFile::remove(from)) {
					kept.append(name);   // (in use: it is in both folders now)
				}
			} else {
				QFile::remove(to);
				kept.append(name);
			}
		}
	}
	Link::Session::SetRomCacheDir(dir.toStdString());
	Link::Session::Get().UnlockRomCopies();
	m_config->setQtOption("romDir", dir, "link");
	Link::Session::Log("roms: folder now " + dir.toStdString() + (move ? " (moved, kept in the old one: " + std::to_string(kept.size()) + ")" : ""));
	if (!kept.isEmpty()) {
		QMessageBox::warning(this, Link::Tr("menu.folder.choose"),
		                     Link::Tr("romdir.kept").arg(QDir::toNativeSeparators(oldDir)).arg(kept.join("\n")));
	}
}

// fullscreen, maximised, or at least three quarters of the screen wide or high
bool Window::linkWindowBig() const {
	if (isFullScreen() || isMaximized()) {
		return true;
	}
	const QScreen* scr = screen();
	if (!scr) {
		return true;
	}
	const QRect area = scr->availableGeometry();
	const QRect mine = frameGeometry();
	return mine.width() >= area.width() * 3 / 4 || mine.height() >= area.height() * 3 / 4;
}

// the pixel-art filter: one of our shaders in the shader folder (0 none, 1 MMPX, 2 xBRZ;
// -1 another shader from the settings)
int Window::linkFilterNow() const {
	const QString path = m_config->getOption("shader");
	if (path.isEmpty()) {
		return 0;
	}
	const QString name = QFileInfo(path).fileName();
	return name == "mmpx.shader" ? 1 : name == "xbrz.shader" ? 2 : -1;
}

void Window::linkSetFilter(int f) {
	if (!m_shaderView || !m_display || !m_display->supportsShaders()) {
		QMessageBox::information(this, Link::Tr("menu.filter"), Link::Tr("filter.nogl"));
		const int now = linkFilterNow();
		for (int i = 0; i < 3; ++i) {
			if (Action* a = m_actions.getAction(QString("linkFilterMode.%1").arg(i))) {
				a->setActive(i == now);
			}
		}
		return;
	}
	if (f == 0) {
		m_shaderView->clearShader();
		return;
	}
	// next to mGBA.exe (the data folder may be given relative to the current folder)
	const QString name = QString("shaders/%1").arg(f == 1 ? "mmpx.shader" : "xbrz.shader");
	QString path = QDir(QCoreApplication::applicationDirPath()).absoluteFilePath(name);
	if (!QFileInfo(path).isDir()) {
		path = QDir(GBAApp::dataDir()).absoluteFilePath(name);
	}
	if (!QFileInfo(path).isDir()) {
		QMessageBox::warning(this, Link::Tr("menu.filter"), Link::Tr("filter.missing").arg(QDir::toNativeSeparators(path)));
		const int now = linkFilterNow();
		for (int i = 0; i < 3; ++i) {
			if (Action* a = m_actions.getAction(QString("linkFilterMode.%1").arg(i))) {
				a->setActive(i == now);
			}
		}
		return;
	}
	// (with the OpenGL renderer at a higher resolution the filters work on the game's own
	// pixels and keep the finer detail of rotated/zoomed parts - see the shaders)
	m_shaderView->loadShader(path);
	m_shaderView->refreshShaders();
}

// the console's state on the PC: battery warnings, the status in the picture, black while it
// is closed - from the link tick
void Window::linkConsoleTick(int state) {
	const auto cs = Link::Get().GetConsoleState();
	if (state == 2 && cs.battery >= 0) {
		if (cs.charging || cs.battery > m_linkWarnedAt + 5) {
			m_linkWarnedAt = 101;
		}
		for (int th : {30, 20, 10}) {
			if (!cs.charging && cs.battery <= th && m_linkWarnedAt > th) {
				// the lowest threshold reached (no three messages at once)
				const int level = cs.battery <= 10 ? 10 : cs.battery <= 20 ? 20 : 30;
				m_linkWarnedAt = level;
				if (Link::NoteShown(Link::Note::Battery)) {
					const char* key = level <= 10 ? "battery.10" : level <= 20 ? "battery.20" : "battery.30";
					const char* key3 = level <= 10 ? "battery.10.3ds" : "battery.low.3ds";
					linkShowMessage(Link::Tr(key).arg(cs.battery));
					Link::Mgba::SetStatusText(QString::fromStdString(Link::Get().Tr3DS(key3)).arg(cs.battery));
				}
				break;
			}
		}
	}
	// the 3DS needs to know: sleep when closed, or stay awake (the game runs on); the time jump
	// (shown there) and the PC's time. Again if it did not arrive
	{
		static std::atomic<uint32_t> sentConn { 0 };
		static std::atomic<int64_t> sentFor { 0 };
		static std::atomic<bool> sending { false };
		static qint64 lastTry = 0;
		const uint32_t opts = m_linkPauseOnLid ? 0 : LINK_OPT_KEEP_AWAKE;
		const uint32_t conn = Link::Mgba::ConnectionCount();
		const int64_t want = (int64_t) m_linkJumpHours * 2 + (opts ? 1 : 0);
		const qint64 now = QDateTime::currentMSecsSinceEpoch();
		if (state == 2 && (conn != sentConn || want != sentFor) && !sending && now - lastTry > 1000) {
			lastTry = now;
			sending = true;
			Link::Background([opts, conn, want] {
				if (Link::Get().SetOptions(opts)) {
					sentFor = want;
					sentConn = conn;
				}
				sending = false;
			});
		}
	}
	// battery/WiFi at the top right of the picture: always (fixed or slowly moving, kind to
	// OLED screens) or for a few seconds every 5..60 minutes (and after each connect)
	int shown = 0;
	if (state == 2 && cs.known) {
		const qint64 now = QDateTime::currentMSecsSinceEpoch();
		const uint32_t conn = Link::Mgba::ConnectionCount();
		if (m_linkStatusMode == 1 || m_linkStatusMode == 2) {
			shown = m_linkStatusMode;
		} else if (m_linkStatusMode == 8) {
			shown = 3;
		} else if (m_linkStatusMode >= 3) {
			const qint64 every = (qint64) kStatusMinutes[std::clamp(m_linkStatusMode - 3, 0, 4)] * 60000;
			if (conn != m_linkStatusConn || now - m_linkStatusShownMs >= every) {
				m_linkStatusConn = conn;
				m_linkStatusShownMs = now;
			}
			if (now - m_linkStatusShownMs < 6000) {
				shown = 2;
			}
		}
	}
	// only in fullscreen or a big window (setting): in a small one it covers the game
	if (shown && m_linkStatusBigOnly && !linkWindowBig()) {
		shown = 0;
	}
	if (m_display) {
		QString text = shown && m_controller ? linkStatusText() : QString();
		// a time jump is on: always a line (fixed), so it is not forgotten (as in melonDS-Link)
		if (m_linkJumpHours != 0 && m_controller && (!m_linkStatusBigOnly || linkWindowBig())) {
			const QString jump = Link::Tr("clock.info").arg(linkJumpText(m_linkJumpHours));
			text = text.isEmpty() ? jump : jump + "\n" + text;
			if (!shown) {
				shown = 1;
			}
		}
		// fast forward from the 3DS (setting): below the others, so they keep their place
		int extra = 0;
		if (m_linkStatusFf && m_controller && !m_controller->isPaused() && Link::Mgba::FastForwarding() &&
		    (!m_linkStatusBigOnly || linkWindowBig())) {
			const QString ff = Link::Tr(Link::Mgba::FastForwardMute() ? "status.ffmute" : "status.ff");
			extra = text.isEmpty() ? 0 : 1;
			text = text.isEmpty() ? ff : text + "\n" + ff;
			if (!shown) {
				shown = 1;
			}
		}
		m_display->setLinkStatus(text, text.isEmpty() ? 0 : shown, extra);
		// closed (or gone) while it plays the game here: paused, and black if wanted
		m_display->setLinkBlackout(m_linkBlackout && m_controller && m_controller->isPaused() &&
		                           (m_linkPausedByLid ||
		                            (m_linkPausedByLoss && Link::Get().GetState() != Link::State::Connected)));
	}
}

// Full screen keeps a 1-pixel window border (Window::enterFullScreen), so Windows keeps
// composing the desktop: without it the window went straight to the screen and G-Sync / VRR
// took over - on the OLED the picture then looked brighter, with more contrast. Windows 11
// draws that border white; here it gets no color and no rounded corners (DWM), back to normal
// when leaving full screen. (Windows 10 ignores both.)
void Window::linkFullScreenFrame(bool fullScreen) {
#ifdef Q_OS_WIN
	typedef HRESULT(WINAPI * SetAttr)(HWND, DWORD, LPCVOID, DWORD);
	static SetAttr setAttr = [] {
		HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
		return dwm ? (SetAttr)(void*) GetProcAddress(dwm, "DwmSetWindowAttribute") : (SetAttr) nullptr;
	}();
	if (!setAttr) {
		return;
	}
	HWND hwnd = reinterpret_cast<HWND>(winId());
	// DWMWA_WINDOW_CORNER_PREFERENCE 33: 1 = do not round, 0 = default
	DWORD corner = fullScreen ? 1 : 0;
	setAttr(hwnd, 33, &corner, sizeof(corner));
	// DWMWA_BORDER_COLOR 34: 0xFFFFFFFE = no border color, 0xFFFFFFFF = default
	DWORD color = fullScreen ? 0xFFFFFFFEu : 0xFFFFFFFFu;
	if (FAILED(setAttr(hwnd, 34, &color, sizeof(color))) && fullScreen) {
		DWORD black = 0x00000000u;
		setAttr(hwnd, 34, &black, sizeof(black));
	}
#else
	Q_UNUSED(fullScreen);
#endif
}

#ifdef Q_OS_WIN
// The 1-pixel border in full screen: paint it black ourselves (Windows would draw it in the
// window frame color, white) - also where DWM has no border color (Windows 10)
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
bool Window::nativeEvent(const QByteArray& eventType, void* message, qintptr* result) {
#else
bool Window::nativeEvent(const QByteArray& eventType, void* message, long* result) {
#endif
	MSG* msg = static_cast<MSG*>(message);
	if (msg && msg->message == WM_NCPAINT && isFullScreen()) {
		HDC dc = GetWindowDC(msg->hwnd);
		if (dc) {
			RECT r;
			GetWindowRect(msg->hwnd, &r);
			OffsetRect(&r, -r.left, -r.top);
			HBRUSH black = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
			FrameRect(dc, &r, black);
			ReleaseDC(msg->hwnd, dc);
		}
		if (result) {
			*result = 0;
		}
		return true;
	}
	if (msg && msg->message == WM_NCACTIVATE && isFullScreen()) {
		// (lParam -1: Windows changes the active state without painting the frame again)
		LRESULT r = DefWindowProcW(msg->hwnd, WM_NCACTIVATE, msg->wParam, -1);
		if (result) {
			*result = r;
		}
		return true;
	}
	return QMainWindow::nativeEvent(eventType, message, result);
}
#endif

// "+1 day", "-3 days", "+5 hours", "+1 day 5 hours"
QString Window::linkJumpText(int hours) const {
	const QString sign = hours > 0 ? QStringLiteral("+") : QStringLiteral("-");
	const int days = std::abs(hours) / 24;
	const int rest = std::abs(hours) % 24;
	QStringList parts;
	if (days) {
		parts << Link::Tr(days == 1 ? "clock.day" : "clock.days").arg(days);
	}
	if (rest) {
		parts << Link::Tr(rest == 1 ? "clock.hour" : "clock.hours").arg(rest);
	}
	return sign + parts.join(' ');
}

// what the game's clock shows now
QDateTime Window::linkGameTime() const {
	return QDateTime::currentDateTime().addSecs((qint64) m_linkJumpHours * 3600);
}

// the game's clock jumps: at once in the game that runs, kept for the next start
void Window::linkSetJump(int hours) {
	hours = std::clamp(hours, -kMaxJumpHours, kMaxJumpHours);
	if (hours == m_linkJumpHours) {
		return;
	}
	m_linkJumpHours = hours;
	m_config->setQtOption("timeJumpDays", hours / 24, "link");
	m_config->setQtOption("timeJumpHours", hours % 24, "link");
	m_config->write();
	mRTCSetTimeJump((int64_t) hours * 3600);
	Link::Get().timeJump = (int64_t) hours * 3600;
	Link::Session::Log("clock: time jump " + std::to_string(hours) + " hours");
	linkShowMessage(hours == 0 ? Link::Tr("clock.real")
	                           : Link::Tr("clock.now").arg(linkJumpText(hours), linkGameTime().toString("dd.MM.yyyy HH:mm")));
	linkRetranslate();
}

// connecting with a time jump: undo it first (the 3DS would get saves of another day)
bool Window::linkJumpNeutralForConnect() {
	if (m_linkJumpHours == 0) {
		return true;
	}
	if (QMessageBox::question(this, QStringLiteral("mGBA-Link"), Link::Tr("clock.connect").arg(linkJumpText(m_linkJumpHours))) != QMessageBox::Yes) {
		return false;
	}
	linkSetJump(0);
	return true;
}

// the game's name and cover for Discord: the name as in the No-Intro list without the region
// ("Pokemon - Smaragd-Edition (Germany)" -> "Pokémon Smaragd-Edition"), the cover from the
// public collection libretro-thumbnails, whose files have the same names
void Window::linkDiscordGame() {
#ifdef USE_DISCORD_RPC
	if (m_playerId != 0 || !m_controller) {
		return;
	}
	const QString file = QFileInfo(windowFilePath()).completeBaseName();
	const QString db = m_controller->dbTitle();
	QString name = db.isEmpty() ? file : db;
	const int bracket = name.indexOf(QLatin1String(" ("));
	if (bracket > 0) {
		name.truncate(bracket);
	}
	if (name.startsWith(QLatin1String("Pokemon"))) {
		name.replace(0, 7, QString::fromUtf8("Pokémon"));
		name.replace(QString::fromUtf8("Pokémon - "), QString::fromUtf8("Pokémon "));
	}
	QString system = QStringLiteral("Nintendo_-_Game_Boy_Advance");
#ifdef M_CORE_GB
	if (m_controller->platform() == mPLATFORM_GB) {
		system = windowFilePath().endsWith(QLatin1String(".gbc"), Qt::CaseInsensitive) ? QStringLiteral("Nintendo_-_Game_Boy_Color")
		                                                                              : QStringLiteral("Nintendo_-_Game_Boy");
	}
#endif
	QStringList covers, titles;
	for (QString n : {db, file}) {
		if (n.isEmpty()) {
			continue;
		}
		// (characters no file name may have are "_" there)
		for (const QChar c : QStringLiteral("&*/:`<>?\\|\"")) {
			n.replace(c, QLatin1Char('_'));
		}
		const QString enc = QString::fromLatin1(QUrl::toPercentEncoding(n, "(),!'"));
		const QString url = QStringLiteral("https://raw.githubusercontent.com/libretro-thumbnails/%1/master/%2/%3.png");
		// (all three at once: the name has "%20" in it)
		covers << url.arg(system, QStringLiteral("Named_Boxarts"), enc);
		titles << url.arg(system, QStringLiteral("Named_Titles"), enc);
	}
	covers.removeDuplicates();
	titles.removeDuplicates();
	Link::Discord::GameStarted(name, covers, titles);
#endif
}

bool Window::linkFullScreenNoVrr() const {
	return linkFlag(m_config, "fullscreenNoVrr", true);
}
