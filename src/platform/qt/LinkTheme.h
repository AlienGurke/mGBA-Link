/* mGBA-Link: dark look like melonDS-Link and Azahar-Link (Fusion with a dark palette, dark
 * Windows title bars), and the "3DS Link" help.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#pragma once

class QApplication;
class QWidget;

namespace QGBA {
namespace LinkTheme {

// before the first window: style, palette and the title bars of all windows
void apply(QApplication* app);
// German texts (mGBA's language setting, else the system's)
bool german();
// "Features and controls..."
void showHelp(QWidget* parent);

}
}
