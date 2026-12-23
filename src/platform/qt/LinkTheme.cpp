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
	"mGBA mit Verbindung zur 3DS-App „3DS Link“: GBA-Spiele vom 3DS am PC spielen, der 3DS als "
	"Controller, das Spielbild auf dem oberen 3DS-Bildschirm, der Spielstand vom 3DS und wieder zurück.\n\n"
	"# Spiele vom 3DS starten\n"
	"- In 3DS Link mit L/R den Reiter „GBA - mGBA“ wählen: die Spiele aus /roms/gba (wie im Advance Menu)\n"
	"- A startet das Spiel hier: die ROM wird beim ersten Mal auf den PC kopiert, der Spielstand "
	"kommt jedes Mal frisch vom 3DS (aus /3ds/open_agb_firm/saves/)\n"
	"- Speichert das Spiel, geht der Spielstand auf den 3DS zurück – vorher kommt ein Backup auf den "
	"PC, und überschrieben wird nur, was beim letzten Abgleich auf dem 3DS war\n"
	"- Ist der Spielstand am PC neuer als der auf dem 3DS, fragt der 3DS, welcher gelten soll\n"
	"- Hat der Spielstand hier eine andere Größe als der auf dem 3DS, wird er nicht übertragen "
	"(beide bleiben im Backup)\n"
	"- Backups: %APPDATA%\\mGBA\\mGBA-Link\\Backups, ROMs: %APPDATA%\\mGBA\\mGBA-Link\\ROMs\n\n"
	"# Mit dem 3DS verbinden (Menü 3DS Link)\n"
	"- Auf dem 3DS die App 3DS Link starten (die neueste Version: ältere kennen mGBA-Link noch nicht)\n"
	"- „Mit 3DS verbinden...“: die IP-Adresse eingeben, die oben auf dem 3DS steht; sie wird gemerkt\n"
	"- Geht die Verbindung verloren, verbindet mGBA-Link von selbst neu; „Trennen“ beendet sie\n"
	"- „Beim Start mit dem 3DS verbinden“: verbindet sich beim Start mit dem zuletzt benutzten 3DS "
	"(standardmäßig an)\n"
	"- Der Zustand steht in der Titelleiste ([3DS: verbunden])\n"
	"- „3DS im Netz suchen, wenn er nicht antwortet“: findet den 3DS, wenn er vom Router eine neue "
	"Adresse bekommen hat (standardmäßig aus; der Router muss die Geräte einander sehen lassen)\n"
	"- Bild auf dem 3DS: Video (H.264, nur New 3DS, flüssiger) oder Kacheln (jeder 3DS, verlustfrei)\n\n"
	"# Bild und Ton am PC (Menü 3DS Link)\n"
	"- HQ-Ton: Bei Spielen mit Nintendos Musik-Engine (z. B. Pokémon) mischt mGBA-Link die "
	"Instrumente selbst in voller Genauigkeit statt des 8-Bit-Mixes des Spiels - ohne dessen Rauschen. "
	"Spiele mit anderer Engine klingen wie bisher\n"
	"- Pixel-Filter: MMPX (scharfe Kanten, der Pixel-Look bleibt) oder xBRZ (glatte Kanten); sie "
	"arbeiten mit den Pixeln des Spiels (auch mit dem OpenGL-Renderer in hoher Auflösung - gedrehte und "
	"gezoomte Teile behalten dann ihre feinen Details) und brauchen den Anzeigetreiber OpenGL. Zum 3DS geht immer das reine Spielbild\n"
	"- 3DS-Akku und WLAN oben rechts: immer, leicht wandernd (schont OLED-Bildschirme) oder alle paar "
	"Minuten kurz; auf Wunsch nur im Vollbild oder großen Fenster\n"
	"- Tonausgabe: WASAPI (Standard) oder DirectSound\n"
	"- Meldungen stehen klein oben links\n\n"
	"# Uhrzeit und Discord (Menü 3DS Link)\n"
	"- Zeitsprung: die Uhr des Spiels um Tage oder Stunden vor oder zurück, sofort (Beeren, Gezeiten in Rubin, Saphir und "
	"Smaragd). Springst du zurück, stehen solche Dinge im Spiel still, bis die Uhr wieder beim alten Tag ist. Vor dem "
	"Verbinden mit dem 3DS geht die Uhr zurück auf die echte Zeit\n"
	"- Discord: Spiel und Cover im Discord-Status (standardmäßig aus)\n\n"
	"# Auf dem 3DS\n"
	"- Tasten wie auf dem GBA: A, B, L, R, Start, Select, Steuerkreuz; das Schiebepad wirkt als Steuerkreuz\n"
	"- ZR halten (oder ZL + ZR): Vorspulen; mit „Vorspulen mit Doppeltipp“ im 3DS-Link-Menü: zweimal kurz tippen, noch einmal tippen beendet es\n"
	"- Das GBA-Bild erscheint auf dem oberen Bildschirm, der untere bleibt dunkel; die Größe stellst du im 3DS-Link-Menü ein (Original, 1,5-fach, ganzer Bildschirm)\n"
	"- Läuft hier ein Spiel, das am PC gestartet wurde, nimmt der 3DS es auch (solange dort kein "
	"anderes Spiel läuft) – sein Spielstand bleibt aber am PC\n"
	"- 3DS zugeklappt oder die Verbindung weg: das Spiel pausiert und das Bild am PC wird schwarz "
	"(beides abschaltbar); das 3DS-Link-Menü pausiert es, wenn das in 3DS Link so eingestellt ist\n"
	"- Sind auch melonDS-Link oder Azahar-Link verbunden, bekommt der Emulator die Tasten, dessen "
	"Spiel du gerade spielst\n\n"
	"# Tastatur (Standard)\n"
	"- Steuerkreuz: Pfeiltasten · A: X · B: Z · L: A · R: S\n"
	"- Start: Eingabe · Select: Rücktaste\n"
	"- Ändern: Werkzeuge > Einstellungen > Tastatur (Controller unter Controller)\n\n"
	"# Spielen\n"
	"- Vorspulen (der Ton behält seine Tonhöhe): Tab halten, Umschalt+Tab ein/aus; Tempo unter Emulation > Vorspulgeschwindigkeit "
	"(hier standardmäßig 3x)\n"
	"- Pause: Strg+P · Neustart: Strg+R · Bild für Bild: Strg+N\n"
	"- Vollbild: F11 oder Doppelklick, Esc beendet ihn; „Vollbild ohne G-Sync / FreeSync“ (an): der Bildschirm bleibt bei seiner vollen Bildrate, ein OLED zeigt die Farben wie auf dem Desktop - aus: G-Sync darf auf 60 Hz gehen\n"
	"- Screenshot: F12\n\n"
	"# Spielstände\n"
	"- Das Spiel speichert wie auf dem GBA in eine .sav-Datei neben der ROM\n"
	"- Savestates (eingefrorener Moment): Umschalt+F1 bis F9 speichern, F1 bis F9 laden\n"
	"- Speichern rückgängig: Umschalt+F11\n\n"
	"# Einstellungen in diesem mGBA\n"
	"- Dunkles Aussehen mit dunkler Titelleiste\n"
	"- Pause, solange das Fenster minimiert ist\n"
	"- Keine Update-Prüfung: Updates des normalen mGBA würden dieses mGBA ersetzen\n";

static const char* const s_helpEn =
	"# mGBA-Link\n"
	"mGBA connected to the 3DS app \"3DS Link\": GBA games from the 3DS played on the PC, the 3DS as a "
	"controller, the game picture on the top 3DS screen, the save from the 3DS and back.\n\n"
	"# Starting games from the 3DS\n"
	"- In 3DS Link pick the tab \"GBA - mGBA\" with L/R: the games in /roms/gba (as in Advance Menu)\n"
	"- A starts the game here: the ROM is copied to the PC the first time, the save comes fresh from "
	"the 3DS every time (from /3ds/open_agb_firm/saves/)\n"
	"- When the game saves, the save goes back to the 3DS - with a backup on the PC first, and only "
	"over what was on the 3DS at the last sync\n"
	"- If the save on the PC is newer than the one on the 3DS, the 3DS asks which one counts\n"
	"- A save here with another size than the one on the 3DS is not sent (both stay in the backups)\n"
	"- Backups: %APPDATA%\\mGBA\\mGBA-Link\\Backups, ROMs: %APPDATA%\\mGBA\\mGBA-Link\\ROMs\n\n"
	"# Connecting to the 3DS (menu 3DS Link)\n"
	"- Start the 3DS Link app on the 3DS (the newest version: older ones don't know mGBA-Link yet)\n"
	"- \"Connect to 3DS...\": type the IP address shown at the top of the 3DS; it is remembered\n"
	"- If the connection is lost, mGBA-Link reconnects by itself; \"Disconnect\" ends it\n"
	"- \"Connect to the 3DS when mGBA-Link starts\": connects to the 3DS used last at start (on by default)\n"
	"- The state is shown in the title bar ([3DS: connected])\n"
	"- \"Look for the 3DS on the network when it does not answer\": finds the 3DS when the router gave "
	"it a new address (off by default; the router must let devices see each other)\n"
	"- Picture on the 3DS: video (H.264, New 3DS only, smoother) or tiles (any 3DS, without loss)\n\n"
	"# Picture and sound on the PC (menu 3DS Link)\n"
	"- HQ sound: for games with Nintendo's sound engine (e.g. Pokemon) mGBA-Link mixes the instruments "
	"itself in full precision instead of the game's 8-bit mix - without its hiss. Games with another "
	"engine sound as before\n"
	"- Pixel filter: MMPX (sharp edges, the pixel look stays) or xBRZ (smooth edges); they work on the "
	"game's own pixels (also with the OpenGL renderer at a high resolution - rotated and zoomed parts "
	"keep their fine detail) and need the OpenGL display driver. The 3DS always gets the plain game picture\n"
	"- 3DS battery and WiFi at the top right: always, moving slightly (kind to OLED screens) or briefly "
	"every few minutes; if wanted only in fullscreen or a big window\n"
	"- Sound output: WASAPI (default) or DirectSound\n"
	"- Messages are shown small at the top left\n\n"
	"# Clock and Discord (menu 3DS Link)\n"
	"- Time jump: the game's clock days or hours ahead or back, at once (berries, tides in Ruby, Sapphire and Emerald). After a "
	"jump back such things stand still in the game until the clock reaches the old day again. Before connecting to the "
	"3DS the clock goes back to the real time\n"
	"- Discord: the game and its cover in the Discord status (off by default)\n\n"
	"# On the 3DS\n"
	"- Buttons as on the GBA: A, B, L, R, Start, Select, D-pad; the circle pad works as the D-pad\n"
	"- Hold ZR (or ZL + ZR): fast forward; with \"Fast forward by double tap\" in the 3DS Link menu: tap twice, tap again to end it\n"
	"- The GBA picture is shown on the top screen, the bottom one stays dark; its size is set in the 3DS Link menu (original, 1.5 times, full screen)\n"
	"- A game started here on the PC is taken by the 3DS too (unless a game runs there) - its save "
	"stays on the PC though\n"
	"- 3DS closed or the connection gone: the game pauses and the picture on the PC goes black (both "
	"can be switched off); the 3DS Link menu pauses it if 3DS Link is set so\n"
	"- If melonDS-Link or Azahar-Link are connected too, the emulator whose game you play gets the buttons\n\n"
	"# Keyboard (default)\n"
	"- D-pad: arrow keys · A: X · B: Z · L: A · R: S\n"
	"- Start: Enter · Select: Backspace\n"
	"- Change: Tools > Settings > Keyboard (controllers under Controllers)\n\n"
	"# Playing\n"
	"- Fast forward (the sound keeps its pitch): hold Tab, Shift+Tab on/off; speed under Emulation > Fast forward speed "
	"(3x by default here)\n"
	"- Pause: Ctrl+P · Reset: Ctrl+R · Next frame: Ctrl+N\n"
	"- Fullscreen: F11 or a double click, Esc leaves it; \"Full screen without G-Sync / FreeSync\" (on): the screen stays at its full refresh rate, an OLED shows the colors as on the desktop - off: G-Sync may go down to 60 Hz\n"
	"- Screenshot: F12\n\n"
	"# Saves\n"
	"- The game saves like on the GBA, into a .sav file next to the ROM\n"
	"- Save states (a frozen moment): Shift+F1 to F9 save, F1 to F9 load\n"
	"- Undo saving: Shift+F11\n\n"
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
