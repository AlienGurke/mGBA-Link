/* Copyright (c) 2013-2015 Jeffrey Pfau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include "MessagePainter.h"

#include "GBAApp.h"

#include <QDateTime>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QPainter>
#include <QtMath>

#include <algorithm>
#include <cmath>

#include <mgba/gba/interface.h>

using namespace QGBA;

MessagePainter::MessagePainter(QObject* parent)
	: QObject(parent)
{
	m_messageFont = GBAApp::app()->monospaceFont();
	m_messageFont.setPixelSize(13);
	m_frameFont = GBAApp::app()->monospaceFont();
	m_frameFont.setPixelSize(10);
	connect(&m_messageTimer, &QTimer::timeout, this, &MessagePainter::clearMessage);
	m_messageTimer.setSingleShot(true);
	m_messageTimer.setInterval(5000);

	clearMessage();
}

void MessagePainter::resize(const QSize& size, qreal scaleFactor) {
	double drawW = size.width();
	double drawH = size.height();
	double area = pow(drawW * drawW * drawW * drawH * drawH, 0.185);
	// (mGBA-Link: under the lock - paint() reads the font and size on the drawing thread)
	QMutexLocker locker(&m_mutex);
	m_scaleFactor = scaleFactor;
	m_world.reset();
	m_world.scale(area / 170., area / 170.);
	m_size = size;
	// mGBA-Link: messages small in a dark, see-through box at the top left (as in
	// melonDS-Link) - a bit bigger in a big window
	m_messageFont = QGuiApplication::font();
	m_messageFont.setPixelSize(std::clamp((int) (drawH / 62), 12, 20));

	QFontMetrics metrics(m_frameFont);
	m_framePoint = QPoint(drawW / m_world.m11() - metrics.height() * 0.1, metrics.height() * 0.75);

	redraw();
	redrawStatus();
}

void MessagePainter::redraw() {
	if (m_message.text().isEmpty()) {
		m_pixmapBuffer.fill(Qt::transparent);
		m_pixmap = m_pixmapBuffer;
		return;
	}
	// mGBA-Link: small text in a rounded, see-through dark box
	const int pad = std::max(4, m_messageFont.pixelSize() / 2);
	const int margin = std::max(6, m_messageFont.pixelSize() * 2 / 3);
	m_message.setTextWidth(std::max(100, m_size.width() - 2 * (margin + pad)));
	m_message.prepare(QTransform(), m_messageFont);
	const QSizeF text = m_message.size();
	const QSizeF box(text.width() + 2 * pad, text.height() + pad * 1.2);
	m_pixmapBuffer = QPixmap(qCeil(box.width() * m_scaleFactor), qCeil(box.height() * m_scaleFactor));
	m_pixmapBuffer.setDevicePixelRatio(m_scaleFactor);
	m_pixmapBuffer.fill(Qt::transparent);

	QPainter painter(&m_pixmapBuffer);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.setPen(Qt::NoPen);
	painter.setBrush(QColor(0, 0, 0, 150));
	painter.drawRoundedRect(QRectF(QPointF(0, 0), box), pad * 0.9, pad * 0.9);
	painter.setFont(m_messageFont);
	painter.setPen(QColor(255, 255, 255, 235));
	painter.drawStaticText(QPointF(pad, pad * 0.6), m_message);
	painter.end();
	m_local = QPoint(margin, margin);
	m_pixmap = m_pixmapBuffer;
}

// the status line as a picture: the same small font, right-aligned at the top right; dimmer
// when it moves (it stays on screen all the time then - OLED)
void MessagePainter::redrawStatus() {
	if (m_status.text().isEmpty() || !m_statusMode.load()) {
		m_statusPixmap = QPixmap();
		return;
	}
	// a line each (battery, WiFi), right-aligned under each other
	const QStringList lines = m_status.text().split('\n');
	const QFontMetricsF fm(m_messageFont);
	const int pad = std::max(4, m_messageFont.pixelSize() / 2);
	qreal width = 0;
	for (const QString& line : lines) {
		width = std::max(width, fm.horizontalAdvance(line));
	}
	const qreal lineHeight = fm.lineSpacing();
	m_statusExtraHeight = lineHeight * m_statusExtra;
	m_statusBox = QSizeF(width + 2 * pad, lineHeight * lines.size() + pad * 1.2);
	QPixmap pix(qCeil(m_statusBox.width() * m_scaleFactor), qCeil(m_statusBox.height() * m_scaleFactor));
	pix.setDevicePixelRatio(m_scaleFactor);
	pix.fill(Qt::transparent);
	QPainter painter(&pix);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.setPen(Qt::NoPen);
	painter.setBrush(QColor(0, 0, 0, 150));
	painter.drawRoundedRect(QRectF(QPointF(0, 0), m_statusBox), pad * 0.9, pad * 0.9);
	painter.setFont(m_messageFont);
	painter.setPen(m_statusMode.load() >= 2 ? QColor(150, 150, 150, 220) : QColor(225, 225, 225, 235));
	for (int i = 0; i < lines.size(); ++i) {
		const qreal y = pad * 0.6 + i * lineHeight;
		painter.drawText(QRectF(pad, y, width, lineHeight), Qt::AlignRight | Qt::AlignVCenter, lines[i]);
	}
	painter.end();
	m_statusPixmap = pix;
}

QPoint MessagePainter::statusPos() const {
	const int margin = std::max(6, m_messageFont.pixelSize() * 2 / 3);
	int dx = 0, dy = 0;
	const double t = QDateTime::currentMSecsSinceEpoch() / 1000.0;
	const int mode = m_statusMode.load();
	if (mode == 3) {
		// back and forth at a constant speed over a bigger area (two unrelated periods), so it
		// sweeps it evenly - also well away from the corner most of the time
		const double h = m_statusBox.height() - m_statusExtraHeight;
		const double rangeY = std::max(0.0, std::min(h * 6, m_size.height() / 3.0 - h));
		const double rangeX = 60;
		auto zigzag = [](double t, double period) {
			const double p = std::fmod(t, period) / period;
			return p < 0.5 ? p * 2.0 : (1.0 - p) * 2.0;
		};
		dy = (int) (zigzag(t, std::max(60.0, 2.0 * rangeY / 0.2)) * rangeY);
		dx = (int) (zigzag(t + 371.0, 2.0 * rangeX / 0.1 * 1.0937) * rangeX);
	} else if (mode == 2) {
		// a pixel every few seconds
		dx = (int) (30.0 * (0.5 - 0.5 * std::cos(t * 6.283185307 / 613.0)));
		dy = (int) (20.0 * (0.5 - 0.5 * std::cos(t * 6.283185307 / 457.0)));
	}
	return QPoint(m_size.width() - margin - (int) m_statusBox.width() - dx, margin + dy);
}

void MessagePainter::setLinkStatus(const QString& text, int mode, int extra) {
	QMutexLocker locker(&m_mutex);
	if (text == m_status.text() && mode == m_statusMode.load() && extra == m_statusExtra) {
		return;
	}
	m_status.setText(text);
	m_statusExtra = extra;
	m_statusMode = text.isEmpty() ? 0 : mode;
	redrawStatus();
}

bool MessagePainter::setLinkBlackout(bool on) {
	return m_blackout.exchange(on) != on;
}

void MessagePainter::paint(QPainter* painter, bool messages) {
	if (m_blackout) {
		// mGBA-Link: nothing lit while the 3DS is closed (OLED)
		painter->fillRect(QRect(-16, -16, m_size.width() + 32, m_size.height() + 32), Qt::black);
		return;
	}
	{
		// (redraw() replaces the picture and its place in the UI thread)
		QMutexLocker locker(&m_mutex);
		if (messages && !m_message.text().isEmpty()) {
			painter->drawPixmap(m_local, m_pixmap);
		}
		if (m_statusMode.load() && !m_statusPixmap.isNull()) {
			painter->drawPixmap(statusPos(), m_statusPixmap);
		}
	}

	if (m_drawFrameCounter) {
		QString frame(tr("Frame %1").arg(m_frameCounter));
		QFontMetrics metrics(m_frameFont);
		painter->setWorldTransform(m_world);
		painter->setRenderHint(QPainter::Antialiasing);
		painter->setFont(m_frameFont);
		painter->setPen(Qt::black);
#if (QT_VERSION >= QT_VERSION_CHECK(5, 11, 0))
		painter->translate(-metrics.horizontalAdvance(frame), 0);
#else
		painter->translate(-metrics.width(frame), 0);
#endif
		const static int ITERATIONS = 11;
		for (int i = 0; i < ITERATIONS; ++i) {
			painter->save();
			painter->translate(cos(i * 2.0 * M_PI / ITERATIONS) * 0.8, sin(i * 2.0 * M_PI / ITERATIONS) * 0.8);
			painter->drawText(m_framePoint, frame);
			painter->restore();
		}
		painter->setPen(Qt::white);
		painter->drawText(m_framePoint, frame);
	}
}

void MessagePainter::showMessage(const QString& message) {
	m_mutex.lock();
	m_message.setText(message);
	redraw();
	m_mutex.unlock();
	m_messageTimer.stop();
	m_messageTimer.start();
}

void MessagePainter::clearMessage() {
	m_mutex.lock();
	m_message.setText(QString());
	redraw();
	m_mutex.unlock();
	m_messageTimer.stop();
}

void MessagePainter::showFrameCounter(uint64_t frameCounter) {
	m_mutex.lock();
	m_frameCounter = frameCounter;
	m_drawFrameCounter = true;
	m_mutex.unlock();
}

void MessagePainter::clearFrameCounter() {
	m_mutex.lock();
	m_drawFrameCounter = false;
	m_mutex.unlock();
}
