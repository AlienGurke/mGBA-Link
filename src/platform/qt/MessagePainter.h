/* Copyright (c) 2013-2015 Jeffrey Pfau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#pragma once

#include <QMutex>
#include <QObject>
#include <QPixmap>
#include <QStaticText>
#include <QTimer>

#include <atomic>

namespace QGBA {

class MessagePainter : public QObject {
Q_OBJECT

public:
	MessagePainter(QObject* parent = nullptr);

	void resize(const QSize& size, qreal scaleFactor);
	void paint(QPainter* painter, bool messages = true);
	void setScaleFactor(qreal factor);

	// mGBA-Link: 3DS battery/WiFi at the top right (mode 0 off, 1 fixed, 2 moving slightly,
	// 3 moving over a bigger area - kind to OLED screens), and all black while the 3DS is
	// closed or gone (the game paused)
	// extra: how many lines at the end come and go (the others keep their place)
	void setLinkStatus(const QString& text, int mode, int extra = 0);
	bool setLinkBlackout(bool on);   // true: changed
	bool hasLinkOverlay() const { return m_blackout || m_statusMode.load() != 0; }

public slots:
	void showMessage(const QString& message);
	void clearMessage();

	void showFrameCounter(uint64_t);
	void clearFrameCounter();

private:
	void redraw();
	void redrawStatus();
	QPoint statusPos() const;

	QMutex m_mutex;
	QStaticText m_status;
	std::atomic<int> m_statusMode{0};
	QPixmap m_statusPixmap;
	QSizeF m_statusBox;
	int m_statusExtra = 0;
	qreal m_statusExtraHeight = 0;
	std::atomic<bool> m_blackout{false};
	QStaticText m_message;
	qreal m_scaleFactor = 1;
	uint64_t m_frameCounter;
	bool m_drawFrameCounter = false;

	QPoint m_local;
	QSize m_size;   // (mGBA-Link: the messages small, in a box at the top left)
	QPixmap m_pixmap;
	QPixmap m_pixmapBuffer;

	QPointF m_framePoint = QPointF(0, 0);
	QFont m_frameFont;

	QTimer m_messageTimer{this};
	QTransform m_world;
	QFont m_messageFont;
};

}
