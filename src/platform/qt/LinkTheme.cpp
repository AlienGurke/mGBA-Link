/* mGBA-Link: dark look like melonDS-Link and Azahar-Link (Fusion with a dark palette, dark
 * Windows title bars), and the "3DS Link" help.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include "LinkTheme.h"

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEvent>
#include <QLocale>
#include <QPalette>
#include <QStyleFactory>
#include <QTextBrowser>
#include <QVBoxLayout>
#include <QWidget>

#ifdef _WIN32
#include <windows.h>
#include <dwmapi.h>
#endif

namespace QGBA {
namespace LinkTheme {

#ifdef _WIN32
// dark title bar (Windows 10 1809+: attribute 19, from 20H1: 20); older Windows ignores it
static void darkTitleBar(QWidget* w) {
	HWND hwnd = reinterpret_cast<HWND>(w->winId());
	BOOL on = TRUE;
	if (FAILED(DwmSetWindowAttribute(hwnd, 20, &on, sizeof(on)))) {
		DwmSetWindowAttribute(hwnd, 19, &on, sizeof(on));
	}
}

class TitleBarFilter : public QObject {
public:
	using QObject::QObject;
	bool eventFilter(QObject* obj, QEvent* event) override {
		if (event->type() == QEvent::Show || event->type() == QEvent::WinIdChange) {
			QWidget* w = qobject_cast<QWidget*>(obj);
			if (w && w->isWindow() && w->testAttribute(Qt::WA_WState_Created)) {
				darkTitleBar(w);
			}
		}
		return QObject::eventFilter(obj, event);
	}
};
#endif

void apply(QApplication* app) {
	app->setStyle(QStyleFactory::create("Fusion"));
	QPalette p;
	const QColor window(32, 32, 32), base(24, 24, 24), button(45, 45, 45), text(240, 240, 240), dim(128, 128, 128);
	const QColor accent(76, 120, 205);
	p.setColor(QPalette::Window, window);
	p.setColor(QPalette::WindowText, text);
	p.setColor(QPalette::Base, base);
	p.setColor(QPalette::AlternateBase, QColor(38, 38, 38));
	p.setColor(QPalette::ToolTipBase, QColor(50, 50, 50));
	p.setColor(QPalette::ToolTipText, text);
	p.setColor(QPalette::PlaceholderText, dim);
	p.setColor(QPalette::Text, text);
	p.setColor(QPalette::Button, button);
	p.setColor(QPalette::ButtonText, text);
	p.setColor(QPalette::BrightText, QColor(255, 90, 90));
	p.setColor(QPalette::Light, QColor(70, 70, 70));
	p.setColor(QPalette::Midlight, QColor(55, 55, 55));
	p.setColor(QPalette::Mid, QColor(40, 40, 40));
	p.setColor(QPalette::Dark, QColor(20, 20, 20));
	p.setColor(QPalette::Shadow, QColor(10, 10, 10));
	p.setColor(QPalette::Link, QColor(110, 160, 240));
	p.setColor(QPalette::Highlight, accent);
	p.setColor(QPalette::HighlightedText, Qt::white);
	p.setColor(QPalette::Disabled, QPalette::Text, dim);
	p.setColor(QPalette::Disabled, QPalette::WindowText, dim);
	p.setColor(QPalette::Disabled, QPalette::ButtonText, dim);
	p.setColor(QPalette::Disabled, QPalette::Highlight, QColor(60, 60, 60));
	p.setColor(QPalette::Disabled, QPalette::HighlightedText, dim);
	app->setPalette(p);
	app->setStyleSheet(QStringLiteral(
		"QToolTip { color: #f0f0f0; background-color: #323232; border: 1px solid #505050; }"
		"QMenuBar { background-color: #202020; }"
		"QMenuBar::item:selected { background-color: #3a3a3a; }"
		"QMenu { background-color: #262626; border: 1px solid #3c3c3c; }"
		"QMenu::item:selected { background-color: #4c78cd; }"
		"QMenu::separator { height: 1px; background: #3c3c3c; margin: 4px 8px; }"));
#ifdef _WIN32
	app->installEventFilter(new TitleBarFilter(app));
#endif
}

bool german() {
	return QLocale().name().startsWith(QLatin1String("de"));
}

static const char* const s_helpDe =
	"# mGBA-Link\n"
	"mGBA mit dem Aussehen von melonDS-Link und Azahar-Link. Die Verbindung zum 3DS (3DS als "
	"Controller, Bild auf dem 3DS, ROMs und Spielstände vom 3DS) kommt als Nächstes.\n\n"
	"# Tastatur (Standard)\n"
	"- Steuerkreuz: Pfeiltasten · A: X · B: Z · L: A · R: S\n"
	"- Start: Eingabe · Select: Rücktaste\n"
	"- Ändern: Werkzeuge > Einstellungen > Tastatur (Controller unter Controller)\n\n"
	"# Spielen\n"
	"- Vorspulen: Tab halten, Umschalt+Tab ein/aus; Tempo unter Emulation > Vorspulgeschwindigkeit "
	"(hier standardmäßig 3x)\n"
	"- Pause: Strg+P · Neustart: Strg+R · Bild für Bild: Strg+N\n"
	"- Vollbild: Alt+Eingabe, Esc beendet ihn\n"
	"- Screenshot: F12\n\n"
	"# Spielstände\n"
	"- Das Spiel speichert wie auf dem GBA in eine .sav-Datei neben der ROM\n"
	"- Savestates (eingefrorener Moment): Umschalt+F1 bis F9 speichern, F1 bis F9 laden\n"
	"- Laden rückgängig: F11 · Speichern rückgängig: Umschalt+F11\n"
	"- Spielstand-Backups und der Weg zum 3DS kommen mit der 3DS-Verbindung\n\n"
	"# Einstellungen in diesem mGBA\n"
	"- Dunkles Aussehen mit dunkler Titelleiste\n"
	"- Pause, solange das Fenster minimiert ist\n"
	"- Keine Update-Prüfung: Updates des normalen mGBA würden dieses mGBA ersetzen\n";

static const char* const s_helpEn =
	"# mGBA-Link\n"
	"mGBA with the look of melonDS-Link and Azahar-Link. The connection to the 3DS (3DS as a "
	"controller, picture on the 3DS, ROMs and saves from the 3DS) comes next.\n\n"
	"# Keyboard (default)\n"
	"- D-pad: arrow keys · A: X · B: Z · L: A · R: S\n"
	"- Start: Enter · Select: Backspace\n"
	"- Change: Tools > Settings > Keyboard (controllers under Controllers)\n\n"
	"# Playing\n"
	"- Fast forward: hold Tab, Shift+Tab on/off; speed under Emulation > Fast forward speed "
	"(3x by default here)\n"
	"- Pause: Ctrl+P · Reset: Ctrl+R · Next frame: Ctrl+N\n"
	"- Fullscreen: Alt+Enter, Esc leaves it\n"
	"- Screenshot: F12\n\n"
	"# Saves\n"
	"- The game saves like on the GBA, into a .sav file next to the ROM\n"
	"- Save states (a frozen moment): Shift+F1 to F9 save, F1 to F9 load\n"
	"- Undo loading: F11 · undo saving: Shift+F11\n"
	"- Save backups and the way to the 3DS come with the 3DS connection\n\n"
	"# Settings of this mGBA\n"
	"- Dark look with a dark title bar\n"
	"- Paused while the window is minimized\n"
	"- No update check: updates of the normal mGBA would replace this mGBA\n";

void showHelp(QWidget* parent) {
	const bool de = german();
	QDialog dlg(parent);
	dlg.setWindowTitle(de ? QString::fromUtf8("mGBA-Link – Funktionen und Bedienung")
	                      : QString::fromUtf8("mGBA-Link – features and controls"));
	dlg.resize(620, 560);
	QVBoxLayout* layout = new QVBoxLayout(&dlg);
	QTextBrowser* text = new QTextBrowser(&dlg);
	text->setMarkdown(QString::fromUtf8(de ? s_helpDe : s_helpEn));
	layout->addWidget(text);
	QDialogButtonBox* buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dlg);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	layout->addWidget(buttons);
	dlg.exec();
}

}
}
