/* Copyright (c) 2013-2019 Jeffrey Pfau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include "DisplayGL.h"

#if defined(BUILD_GL) || defined(BUILD_GLES2) || defined(BUILD_GLES3) || defined(USE_EPOXY)

#include <QApplication>
#include <QMutexLocker>
#include <QOpenGLFunctions>
#include <QOpenGLExtraFunctions>
#ifdef QT_OPENGL_ES_2
#include <QOpenGLFunctions_ES2>
using QOpenGLFunctions_Baseline = QOpenGLFunctions_ES2;
#else
#include <QOpenGLFunctions_3_2_Core>
using QOpenGLFunctions_Baseline = QOpenGLFunctions_3_2_Core;
#endif
#include <QOpenGLPaintDevice>
#include <QResizeEvent>
#include <QScreen>
#include <QTimer>
#include <QWindow>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

#include <mgba/core/core.h>
#include <mgba-util/math.h>
#include "link/LinkMgba.h"
#include "link/LinkFramePacer.h"
#ifdef BUILD_GL
#include "platform/opengl/gl.h"
#endif
#if defined(BUILD_GLES2) || defined(BUILD_GLES3)
#include "platform/opengl/gles2.h"
#ifdef _WIN32
#include <epoxy/wgl.h>
#endif
#endif

#ifdef _WIN32
#include <windows.h>
#elif defined(Q_OS_MAC)
#include <OpenGL/OpenGL.h>
#endif
#ifdef USE_GLX
#define GLX_GLXEXT_PROTOTYPES
typedef struct _XDisplay Display;
#include <GL/glx.h>
#include <GL/glxext.h>
#endif
#ifdef USE_EGL
#include <EGL/egl.h>
#endif

#ifdef _WIN32
#define OVERHEAD_NSEC 1000000
#else
#define OVERHEAD_NSEC 300000
#endif

#include "OpenGLBug.h"

using namespace QGBA;

QHash<QSurfaceFormat, bool> DisplayGL::s_supports;

uint qHash(const QSurfaceFormat& format, uint seed) {
	QByteArray representation;
	QDataStream stream(&representation, QIODevice::WriteOnly);
	stream << format.version() << format.renderableType() << format.profile();
	return qHash(representation, seed);
}

mGLWidget::mGLWidget(QWidget* parent)
	: QOpenGLWidget(parent)
{
	setUpdateBehavior(QOpenGLWidget::PartialUpdate);

	connect(&m_refresh, &QTimer::timeout, this, static_cast<void (QWidget::*)()>(&QWidget::update));
}

mGLWidget::~mGLWidget() {
	// This is needed for unique_ptr<QOpenGLPaintDevice> to work
}

void mGLWidget::initializeGL() {
	m_vao = std::make_unique<QOpenGLVertexArrayObject>();
	m_vao->create();

	m_program = std::make_unique<QOpenGLShaderProgram>();
	m_program->create();

	m_program->addShaderFromSourceCode(QOpenGLShader::Vertex, R"(#version 150 core
		in vec4 position;
		out vec2 texCoord;
		void main() {
			gl_Position = position;
			texCoord = (position.st + 1.0) * 0.5;
		})");

	m_program->addShaderFromSourceCode(QOpenGLShader::Fragment, R"(#version 150 core
		in vec2 texCoord;
		out vec4 color;
		uniform sampler2D tex;
		void main() {
			color = vec4(texture(tex, texCoord).rgb, 1.0);
		})");

	m_program->link();
	m_program->setUniformValue("tex", 0);
	m_positionLocation = m_program->attributeLocation("position");

	m_vaoDone = false;
	m_tex = 0;

	m_paintDev = std::make_unique<QOpenGLPaintDevice>();
}

bool mGLWidget::finalizeVAO() {
	if (!context() || !m_vao) {
		return false;
	}
	QOpenGLFunctions_Baseline* fn = context()->versionFunctions<QOpenGLFunctions_Baseline>();
	if (!fn) {
		return false;
	}
	fn->glGetError(); // Clear the error
	m_vao->bind();
	fn->glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
	fn->glEnableVertexAttribArray(m_positionLocation);
	fn->glVertexAttribPointer(m_positionLocation, 2, GL_FLOAT, GL_FALSE, 0, NULL);
	m_vao->release();
	if (fn->glGetError() == GL_NO_ERROR) {
		m_vaoDone = true;
	}
	return m_vaoDone;
}

void mGLWidget::reset() {
	m_vaoDone = false;
}

void mGLWidget::paintGL() {
	if (!m_vaoDone && !finalizeVAO()) {
		return;
	}
	if (!m_tex) {
		m_refresh.start(10);
		return;
	}
	QOpenGLFunctions_Baseline* fn = context()->versionFunctions<QOpenGLFunctions_Baseline>();
	m_program->bind();
	m_vao->bind();
	fn->glBindTexture(GL_TEXTURE_2D, m_tex);
	fn->glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
	fn->glBindTexture(GL_TEXTURE_2D, 0);
	m_vao->release();
	m_program->release();

	// TODO: Better timing
	++m_refreshResidue;
	if (m_refreshResidue == 3) {
		m_refresh.start(16);
		m_refreshResidue = 0;
	} else {
		m_refresh.start(17);
	}

	if (m_messagePainter && (m_showOSD || m_messagePainter->hasLinkOverlay())) {
		qreal r = window()->devicePixelRatio();
		m_paintDev->setDevicePixelRatio(r);
		m_paintDev->setSize(size() * r);
		QPainter painter(m_paintDev.get());
		m_messagePainter->paint(&painter, m_showOSD);
		painter.end();
	}
}

void mGLWidget::setMessagePainter(MessagePainter* messagePainter) {
	m_messagePainter = messagePainter;
}

void mGLWidget::setShowOSD(bool showOSD) {
	m_showOSD = showOSD;
}

DisplayGL::DisplayGL(const QSurfaceFormat& format, QWidget* parent)
	: Display(parent)
{
	setAttribute(Qt::WA_NativeWindow);
	window()->windowHandle()->setFormat(format);
	windowHandle()->setSurfaceType(QSurface::OpenGLSurface);
	windowHandle()->destroy();
	windowHandle()->create();

#ifdef USE_SHARE_WIDGET
	bool useShareWidget = true;
#else
	// TODO: Does using this on Wayland help?
	bool useShareWidget = false;
#endif

	if (useShareWidget) {
		m_gl = new mGLWidget;
		m_gl->setAttribute(Qt::WA_NativeWindow);
		m_gl->setFormat(format);
		m_gl->setMessagePainter(messagePainter());
		QBoxLayout* layout = new QVBoxLayout;
		layout->addWidget(m_gl);
		layout->setContentsMargins(0, 0, 0, 0);
		setLayout(layout);
	} else {
		m_gl = nullptr;
	}

	m_painter = std::make_unique<PainterGL>(windowHandle(), m_gl, format);
	m_drawThread.setObjectName("Painter Thread");
	m_painter->setThread(&m_drawThread);

	connect(&m_drawThread, &QThread::started, m_painter.get(), &PainterGL::create);
	connect(m_painter.get(), &PainterGL::started, this, [this] {
		m_hasStarted = true;
		resizePainter();
		emit drawingStarted();
	});
	m_drawThread.start();
}

DisplayGL::~DisplayGL() {
	stopDrawing();
	QMetaObject::invokeMethod(m_painter.get(), "destroy", Qt::BlockingQueuedConnection);
	m_drawThread.exit();
	m_drawThread.wait();
}

bool DisplayGL::supportsShaders() const {
	return m_painter->supportsShaders();
}

VideoShader* DisplayGL::shaders() {
	VideoShader* shaders = nullptr;
	QMetaObject::invokeMethod(m_painter.get(), "shaders", Qt::BlockingQueuedConnection, Q_RETURN_ARG(VideoShader*, shaders));
	return shaders;
}

void DisplayGL::startDrawing(std::shared_ptr<CoreController> controller) {
	if (m_isDrawing) {
		return;
	}
	m_isDrawing = true;
	m_painter->setContext(controller);
	m_painter->setMessagePainter(messagePainter());
	m_context = controller;
	if (videoProxy()) {
		videoProxy()->moveToThread(&m_drawThread);
	}

	lockAspectRatio(isAspectRatioLocked());
	lockIntegerScaling(isIntegerScalingLocked());
	interframeBlending(hasInterframeBlending());
	showOSDMessages(isShowOSD());
	showFrameCounter(isShowFrameCounter());
	filter(isFiltered());

#if (QT_VERSION >= QT_VERSION_CHECK(5, 6, 0))
	messagePainter()->resize(size(), devicePixelRatioF());
#else
	messagePainter()->resize(size(), devicePixelRatio());
#endif

	CoreController::Interrupter interrupter(m_context);
	QMetaObject::invokeMethod(m_painter.get(), "start");
	if (!m_gl) {
		if (shouldDisableUpdates()) {
			setUpdatesEnabled(false);
		}
	} else {
		show();
		m_gl->reset();
	}
}

bool DisplayGL::supportsFormat(const QSurfaceFormat& format) {
	if (!s_supports.contains(format)) {
		QOpenGLContext context;
		context.setFormat(format);
		if (!context.create()) {
			s_supports[format] = false;
			return false;
		}
		auto foundVersion = context.format().version();
		if (foundVersion == format.version()) {
			// Match!
			s_supports[format] = true;
		} else if (format.version() >= qMakePair(3, 2) && foundVersion > format.version()) {
			// At least as good
			s_supports[format] = true;
		} else if (format.majorVersion() == 1 && (foundVersion < qMakePair(3, 0) ||
		           context.format().profile() == QSurfaceFormat::CompatibilityProfile ||
		           context.format().testOption(QSurfaceFormat::DeprecatedFunctions))) {
			// Supports the old stuff
			QOffscreenSurface surface;
			surface.create();
			if (!context.makeCurrent(&surface)) {
				s_supports[format] = false;
				return false;
			}
#ifdef Q_OS_WIN
			QLatin1String renderer(reinterpret_cast<const char*>(context.functions()->glGetString(GL_RENDERER)));
			if (renderer == "GDI Generic") {
				// Windows' software OpenGL 1.1 implementation is not sufficient
				s_supports[format] = false;
				return false;
			}
#endif
			s_supports[format] = context.hasExtension("GL_EXT_blend_color"); // Core as of 1.2
			context.doneCurrent();
		} else if (!context.isOpenGLES() && format.version() >= qMakePair(2, 1) && foundVersion < qMakePair(3, 0) && foundVersion >= qMakePair(2, 1)) {
			// Weird edge case we support if ARB_framebuffer_object is present
			QOffscreenSurface surface;
			surface.create();
			if (!context.makeCurrent(&surface)) {
				s_supports[format] = false;
				return false;
			}
			s_supports[format] = context.hasExtension("GL_ARB_framebuffer_object");
			context.doneCurrent();
		} else {
			// No match
			s_supports[format] = false;
		}
	}
	return s_supports[format];
}

void DisplayGL::stopDrawing() {
	if (m_hasStarted || m_isDrawing) {
		m_isDrawing = false;
		m_hasStarted = false;
		CoreController::Interrupter interrupter(m_context);
		m_painter->stop();
		if (m_gl) {
			hide();
		}
		setUpdatesEnabled(true);
	}
	m_context.reset();
}

void DisplayGL::pauseDrawing() {
	if (m_hasStarted) {
		m_isDrawing = false;
		QMetaObject::invokeMethod(m_painter.get(), "pause", Qt::BlockingQueuedConnection);
		if (!shouldDisableUpdates()) {
			setUpdatesEnabled(true);
		}
	}
}

void DisplayGL::unpauseDrawing() {
	if (m_hasStarted) {
		m_isDrawing = true;
		QMetaObject::invokeMethod(m_painter.get(), "unpause", Qt::BlockingQueuedConnection);
		if (!m_gl && shouldDisableUpdates()) {
			setUpdatesEnabled(false);
		}
	}
}

void DisplayGL::forceDraw() {
	if (m_hasStarted) {
		QMetaObject::invokeMethod(m_painter.get(), "forceDraw");
	}
}

void DisplayGL::lockAspectRatio(bool lock) {
	Display::lockAspectRatio(lock);
	QMetaObject::invokeMethod(m_painter.get(), "lockAspectRatio", Q_ARG(bool, lock));
}

void DisplayGL::lockIntegerScaling(bool lock) {
	Display::lockIntegerScaling(lock);
	QMetaObject::invokeMethod(m_painter.get(), "lockIntegerScaling", Q_ARG(bool, lock));
}

void DisplayGL::interframeBlending(bool enable) {
	Display::interframeBlending(enable);
	QMetaObject::invokeMethod(m_painter.get(), "interframeBlending", Q_ARG(bool, enable));
}

void DisplayGL::showOSDMessages(bool enable) {
	Display::showOSDMessages(enable);
	if (m_gl) {
		m_gl->setShowOSD(enable);
	}
	QMetaObject::invokeMethod(m_painter.get(), "showOSD", Q_ARG(bool, enable));
}

void DisplayGL::showFrameCounter(bool enable) {
	Display::showFrameCounter(enable);
	QMetaObject::invokeMethod(m_painter.get(), "showFrameCounter", Q_ARG(bool, enable));
}

void DisplayGL::filter(bool filter) {
	Display::filter(filter);
	QMetaObject::invokeMethod(m_painter.get(), "filter", Q_ARG(bool, filter));
}

void DisplayGL::swapInterval(int interval) {
	QMetaObject::invokeMethod(m_painter.get(), "swapInterval", Q_ARG(int, interval));
}

void DisplayGL::framePosted() {
	m_painter->enqueue(m_context->drawContext());
	QMetaObject::invokeMethod(m_painter.get(), "draw");
}

void DisplayGL::setShaders(struct VDir* shaders) {
	QMetaObject::invokeMethod(m_painter.get(), "setShaders", Qt::BlockingQueuedConnection, Q_ARG(struct VDir*, shaders));
}

void DisplayGL::clearShaders() {
	QMetaObject::invokeMethod(m_painter.get(), "clearShaders", Qt::BlockingQueuedConnection);
}

void DisplayGL::resizeContext() {
	m_painter->interrupt();
	QMetaObject::invokeMethod(m_painter.get(), "resizeContext");
}

void DisplayGL::setVideoScale(int scale) {
	if (m_context) {
		m_painter->interrupt();
		mCoreConfigSetIntValue(&m_context->thread()->core->config, "videoScale", scale);
	}
	QMetaObject::invokeMethod(m_painter.get(), "resizeContext");
}

void DisplayGL::resizeEvent(QResizeEvent* event) {
	Display::resizeEvent(event);
	resizePainter();
}

void DisplayGL::resizePainter() {
	if (m_hasStarted) {
		QMetaObject::invokeMethod(m_painter.get(), "resize", Qt::BlockingQueuedConnection, Q_ARG(QSize, size()));
	}
}

bool DisplayGL::shouldDisableUpdates() {
	if (QGuiApplication::platformName() == "windows") {
		return true;
	}
	if (QGuiApplication::platformName() == "xcb") {
		return true;
	}
	return false;
}

void DisplayGL::setVideoProxy(std::shared_ptr<VideoProxy> proxy) {
	Display::setVideoProxy(proxy);
	if (proxy) {
		proxy->moveToThread(&m_drawThread);
	}
	m_painter->setVideoProxy(proxy);
}

int DisplayGL::framebufferHandle() {
	return m_painter->glTex();
}

PainterGL::PainterGL(QWindow* window, mGLWidget* widget, const QSurfaceFormat& format)
	: m_window(window)
	, m_format(format)
	, m_widget(widget)
{
	if (widget) {
		m_format = widget->format();
		QOffscreenSurface* surface = new QOffscreenSurface;
		surface->setScreen(window->screen());
		surface->setFormat(m_format);
		surface->create();
		m_surface = surface;
	} else {
		m_surface = m_window;
	}
	m_supportsShaders = m_format.version() >= qMakePair(2, 0);
	for (auto& buf : m_buffers) {
		m_free.append(&buf.front());
	}
	connect(&m_drawTimer, &QTimer::timeout, this, &PainterGL::draw);
	m_drawTimer.setSingleShot(true);
	connect(&m_repeatTimer, &QTimer::timeout, this, &PainterGL::linkRepeat);
	m_repeatTimer.setSingleShot(true);
	m_repeatTimer.setTimerType(Qt::PreciseTimer);
}

// mGBA-Link: with the OpenGL renderer the picture is only in its texture (glTex(), at the
// "videoScale" resolution; the CPU frame buffer stays empty). For the 3DS it is scaled down
// to 240x160 (nearest: the game's own pixels) into a small framebuffer and read back into a
// pixel buffer object - asynchronously, collected after the swap or at the next frame, so
// neither this thread nor the emulation waits for the GPU. It is the raw game picture:
// shaders and interframe blending only act on the way to the window
struct PainterGL::LinkReadback {
	static constexpr int kW = 240;
	static constexpr int kH = 160;
	static constexpr int kSlots = 3;
	bool checked = false;
	bool usable = false;
#if defined(BUILD_GLES3)
	GLuint fbo[2] = {};   // [0] reads the renderer's texture, [1] the 240x160 picture
	GLuint rb = 0;
	GLuint pbo[kSlots] = {};
	GLsync fence[kSlots] = {};
	uint64_t frame[kSlots] = {};
	uint64_t order[kSlots] = {};
	uint64_t seq = 0;
#endif
};

PainterGL::~PainterGL() {
	if (m_gl) {
		destroy();
	}
}

void PainterGL::setThread(QThread* thread) {
	moveToThread(thread);
	m_drawTimer.moveToThread(thread);
	m_repeatTimer.moveToThread(thread);
}

void PainterGL::makeCurrent() {
	m_gl->makeCurrent(m_surface);
#if defined(_WIN32) && defined(USE_EPOXY)
	epoxy_handle_external_wglMakeCurrent();
#endif
}

void PainterGL::create() {
	m_gl = std::make_unique<QOpenGLContext>();
	m_gl->setFormat(m_format);
	if (m_widget) {
		m_gl->setShareContext(m_widget->context());
	}
	m_gl->create();
	makeCurrent();

#ifdef BUILD_GL
	mGLContext* glBackend;
#endif
#if defined(BUILD_GLES2) || defined(BUILD_GLES3)
	mGLES2Context* gl2Backend;
#endif

	if (!m_widget) {
		m_paintDev = std::make_unique<QOpenGLPaintDevice>();
	}

#if defined(BUILD_GLES2) || defined(BUILD_GLES3)
	if (m_supportsShaders) {
		gl2Backend = static_cast<mGLES2Context*>(malloc(sizeof(mGLES2Context)));
		mGLES2ContextCreate(gl2Backend);
		m_backend = &gl2Backend->d;
	}
#endif

#ifdef BUILD_GL
	 if (!m_backend) {
		glBackend = static_cast<mGLContext*>(malloc(sizeof(mGLContext)));
		mGLContextCreate(glBackend);
		m_backend = &glBackend->d;
	}
#endif
	m_backend->swap = [](VideoBackend* v) {
		PainterGL* painter = static_cast<PainterGL*>(v->user);
		if (!painter->m_gl->isValid()) {
			return;
		}
		painter->m_gl->swapBuffers(painter->m_surface);
		painter->makeCurrent();

#if defined(BUILD_GLES2) || defined(BUILD_GLES3)
		mGLES2Context* gl2Backend = reinterpret_cast<mGLES2Context*>(painter->m_backend);
		if (painter->m_widget && painter->supportsShaders()) {
			QOpenGLFunctions* fn = painter->m_gl->functions();
			fn->glFinish();
			painter->m_widget->setTex(painter->m_finalTex[painter->m_finalTexIdx]);
			painter->m_finalTexIdx ^= 1;
			gl2Backend->finalShader.tex = painter->m_finalTex[painter->m_finalTexIdx];
			mGLES2ContextUseFramebuffer(gl2Backend);
		}
#endif
	};

	m_backend->init(m_backend, 0);
#if defined(BUILD_GLES2) || defined(BUILD_GLES3)
	if (m_supportsShaders) {
		if (m_widget) {
			m_widget->setVBO(gl2Backend->vbo);

			gl2Backend->finalShader.tex = 0;
			mGLES2ContextUseFramebuffer(gl2Backend);
			m_finalTex[0] = gl2Backend->finalShader.tex;

			gl2Backend->finalShader.tex = 0;
			mGLES2ContextUseFramebuffer(gl2Backend);
			m_finalTex[1] = gl2Backend->finalShader.tex;

			m_finalTexIdx = 0;
			gl2Backend->finalShader.tex = m_finalTex[m_finalTexIdx];
		}
		m_shader.preprocessShader = static_cast<void*>(&reinterpret_cast<mGLES2Context*>(m_backend)->initialShader);
	}
#endif

	m_backend->user = this;
	m_backend->filter = false;
	m_backend->lockAspectRatio = false;
	m_backend->interframeBlending = false;
	m_gl->doneCurrent();

	emit created();
}

void PainterGL::destroy() {
	if (!m_gl) {
		return;
	}
	makeCurrent();
	linkFree();
#if defined(BUILD_GLES2) || defined(BUILD_GLES3)
	if (m_shader.passes) {
		mGLES2ShaderFree(&m_shader);
	}
#endif
	m_backend->deinit(m_backend);
	m_gl->doneCurrent();
	m_paintDev.reset();
	m_gl.reset();

	free(m_backend);
	m_backend = nullptr;
}

void PainterGL::setContext(std::shared_ptr<CoreController> context) {
	m_context = context;
}

void PainterGL::resizeContext() {
	if (!m_context) {
		return;
	}

	if (m_started) {
		mCore* core = m_context->thread()->core;
		core->reloadConfigOption(core, "videoScale", NULL);
	}
	m_interrupter.resume();

	QSize size = m_context->screenDimensions();
	if (m_dims == size) {
		return;
	}
	dequeueAll(false);
	m_backend->setDimensions(m_backend, size.width(), size.height());
}

void PainterGL::setMessagePainter(MessagePainter* messagePainter) {
	m_messagePainter = messagePainter;
}

void PainterGL::resize(const QSize& size) {
	qreal r = m_window->devicePixelRatio();
	m_size = size;
	if (m_paintDev) {
		m_paintDev->setSize(m_size * r);
		m_paintDev->setDevicePixelRatio(r);
	}
	if (m_started && !m_active) {
		forceDraw();
	}
}

void PainterGL::lockAspectRatio(bool lock) {
	m_backend->lockAspectRatio = lock;
	resize(m_size);
}

void PainterGL::lockIntegerScaling(bool lock) {
	m_backend->lockIntegerScaling = lock;
	resize(m_size);
}

void PainterGL::interframeBlending(bool enable) {
	m_backend->interframeBlending = enable;
}

void PainterGL::showOSD(bool enable) {
	m_showOSD = enable;
}

void PainterGL::showFrameCounter(bool enable) {
	m_showFrameCounter = enable;
}

void PainterGL::filter(bool filter) {
	m_backend->filter = filter;
	if (m_started && !m_active) {
		forceDraw();
	}
}

void PainterGL::swapInterval(int interval) {
	if (!m_started) {
		return;
	}
	m_swapInterval = interval;
#ifdef Q_OS_WIN
	wglSwapIntervalEXT(interval);
#elif defined(Q_OS_MAC)
	CGLSetParameter(CGLGetCurrentContext(), kCGLCPSwapInterval, &interval);
#else
#ifdef USE_GLX
	if (QGuiApplication::platformName() == "xcb") {
		::Display* display = glXGetCurrentDisplay();
		GLXDrawable drawable = glXGetCurrentDrawable();
		glXSwapIntervalEXT(display, drawable, interval);
	}
#endif
#ifdef USE_EGL
	if (QGuiApplication::platformName().contains("egl")) {
		EGLDisplay display = eglGetCurrentDisplay();
		eglSwapInterval(display, interval);
	}
#endif
#endif
}

#ifndef GL_DEBUG_OUTPUT_SYNCHRONOUS
#define GL_DEBUG_OUTPUT_SYNCHRONOUS 0x8242
#endif

void PainterGL::start() {
	makeCurrent();
#if defined(BUILD_GLES3) && !defined(Q_OS_MAC)
	if (glContextHasBug(OpenGLBug::GLTHREAD_BLOCKS_SWAP)) {
		// Suggested on Discord as a way to strongly hint that glthread should be disabled
		// See https://gitlab.freedesktop.org/mesa/mesa/-/issues/8035
		QOpenGLFunctions* fn = m_gl->functions();
		fn->glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
	}
#endif

#if defined(BUILD_GLES2) || defined(BUILD_GLES3)
	if (m_supportsShaders && m_shader.passes) {
		mGLES2ShaderAttach(reinterpret_cast<mGLES2Context*>(m_backend), static_cast<mGLES2Shader*>(m_shader.passes), m_shader.nPasses);
	}
#endif
	resizeContext();

	m_buffer = nullptr;
	m_active = true;
	m_started = true;
	swapInterval(1);
	emit started();
}

void PainterGL::draw() {
	if (!m_started || m_queue.isEmpty()) {
		return;
	}

	if (m_interrupter.held()) {
		// A resize event is pending; that needs to happen first
		if (!m_drawTimer.isActive()) {
			m_drawTimer.start(0);
		}
		return;
	}

	mCoreSync* sync = &m_context->thread()->impl->sync;
	if (Link::FramePacer::Enabled()) {
		// mGBA-Link's frame pacer gives the emulation its even rhythm. The picture is then only
		// drawn here: take the newest frame and let go of the sync at once. mGBA's own way
		// waited here up to a frame long (and then for the screen's vsync) while holding the
		// sync, so the emulation thread stood still in mCoreSyncPostFrame - a frame then took
		// 8-17 ms instead of 3, in full screen exactly the screen's rhythm (59.6 frames/s) and the
		// sound ran dry every few seconds (log 20.12. 22:57). Waiting for vsync in swap only
		// holds up this thread; older frames that came in meanwhile are skipped (no lag).
		bool fresh = mCoreSyncWaitFrameStart(sync);
		if (fresh) {
			dequeueNewest();
		}
		mCoreSyncWaitFrameEnd(sync);
		if (!fresh) {
			return;
		}
		if (m_swapInterval != 1) {
			swapInterval(1);
		}
		m_repeatTimer.stop();
		linkCapture();
		m_delayTimer.restart();
		performDraw();
		m_backend->swap(m_backend);
		linkCollect();
		linkRepeatSchedule();
		return;
	}
	if (!mCoreSyncWaitFrameStart(sync)) {
		mCoreSyncWaitFrameEnd(sync);
		if (!sync->audioWait && !sync->videoFrameWait) {
			return;
		}
		if (m_delayTimer.elapsed() >= 1000 / m_window->screen()->refreshRate()) {
			return;
		}
		if (!m_drawTimer.isActive()) {
			m_drawTimer.start(1);
		}
		return;
	}
	int wantSwap = sync->audioWait || sync->videoFrameWait;
	if (m_swapInterval != wantSwap) {
		swapInterval(wantSwap);
	}
	dequeue();
	bool forceRedraw = true;
	if (!m_delayTimer.isValid()) {
		m_delayTimer.start();
	} else {
		if (wantSwap) {
			while (m_delayTimer.nsecsElapsed() + OVERHEAD_NSEC < 1000000000 / sync->fpsTarget) {
				QThread::usleep(500);
			}
			forceRedraw = sync->videoFrameWait;
		}
		if (!forceRedraw) {
			forceRedraw = m_delayTimer.nsecsElapsed() + OVERHEAD_NSEC >= 1000000000 / m_window->screen()->refreshRate();
		}
	}
	mCoreSyncWaitFrameEnd(sync);
	linkCapture();

	if (forceRedraw) {
		m_delayTimer.restart();
		performDraw();
		m_backend->swap(m_backend);
		linkCollect();
	}
}

void PainterGL::forceDraw() {
	performDraw();
	if (!m_context->thread()->impl->sync.audioWait && !m_context->thread()->impl->sync.videoFrameWait) {
		if (m_delayTimer.elapsed() < 1000 / m_window->screen()->refreshRate()) {
			return;
		}
		m_delayTimer.restart();
	}
	m_backend->swap(m_backend);
}

void PainterGL::stop() {
	m_started = false;
	QMetaObject::invokeMethod(this, "doStop", Qt::BlockingQueuedConnection);
}

void PainterGL::doStop() {
	m_drawTimer.stop();
	m_repeatTimer.stop();
	m_active = false;
	m_started = false;
	dequeueAll(false);
	if (m_context) {
		if (m_videoProxy) {
			m_videoProxy->detach(m_context.get());
		}
		m_context->setFramebufferHandle(-1);
		m_context.reset();
		if (m_videoProxy) {
			m_videoProxy->processData();
		}
	}
	m_backend->clear(m_backend);
	m_backend->swap(m_backend);
	if (m_videoProxy) {
		m_videoProxy->reset();
		m_videoProxy->moveToThread(m_window->thread());
		m_videoProxy.reset();
	}
}

void PainterGL::pause() {
	m_drawTimer.stop();
	m_active = false;
	dequeueAll(true);
}

void PainterGL::unpause() {
	m_active = true;
}

void PainterGL::performDraw() {
	float r = m_window->devicePixelRatio();
	m_backend->resized(m_backend, m_size.width() * r, m_size.height() * r);
	if (m_buffer) {
		m_backend->postFrame(m_backend, m_buffer);
	}
	m_backend->drawFrame(m_backend);
	if (m_messagePainter && (m_showOSD || m_messagePainter->hasLinkOverlay()) && m_paintDev && !glContextHasBug(OpenGLBug::IG4ICD_CRASH)) {
		m_painter.begin(m_paintDev.get());
		m_messagePainter->paint(&m_painter, m_showOSD);
		m_painter.end();
	}
}

void PainterGL::enqueue(const uint32_t* backing) {
	QMutexLocker locker(&m_mutex);
	uint32_t* buffer = nullptr;
	if (backing) {
		if (m_free.isEmpty()) {
			buffer = m_queue.dequeue();
		} else {
			buffer = m_free.takeLast();
		}
		if (buffer) {
			QSize size = m_context->screenDimensions();
			memcpy(buffer, backing, size.width() * size.height() * BYTES_PER_PIXEL);
		}
	}
	m_queue.enqueue(buffer);
}

void PainterGL::dequeue() {
	QMutexLocker locker(&m_mutex);
	if (!m_queue.isEmpty()) {
		uint32_t* buffer = m_queue.dequeue();
		if (m_buffer) {
			m_free.append(m_buffer);
		}
		m_buffer = buffer;
	}
}

// G-Sync / FreeSync in full screen (Link::FramePacer::VrrActive): with variable refresh the
// screen shows a picture when it comes, so at 60 frames/s it would run at 60 Hz - on an OLED the
// picture then gets brighter / its gamma shifts. So the same frame is shown n times, evenly
// (60 x 4 = 240 Hz on a 280 Hz screen): the screen stays near its full rate and every game frame
// still lasts exactly the same time.
void PainterGL::linkRepeatSchedule() {
	m_repeatDone = 1;
	m_repeatCount = 1;
	if (!Link::FramePacer::VrrActive() || !m_started || !m_context) {
		return;
	}
	const double fps = m_context->thread()->impl->sync.fpsTarget;
	const double hz = m_window->screen() ? m_window->screen()->refreshRate() : 60.0;
	if (fps <= 0 || hz <= 0) {
		return;
	}
	m_repeatCount = std::max(1, std::min(8, (int) std::floor(hz * 0.95 / fps)));
	if (m_repeatCount <= 1) {
		return;
	}
	m_repeatPeriodMs = 1000.0 / fps / m_repeatCount;
	m_repeatClock.restart();
	m_repeatTimer.start(std::max(1, (int) std::lround(m_repeatPeriodMs)));
}

void PainterGL::linkRepeat() {
	if (!m_started || !m_active || m_repeatDone >= m_repeatCount || !Link::FramePacer::VrrActive()) {
		return;
	}
	if (m_interrupter.held()) {
		return;
	}
	performDraw();
	m_backend->swap(m_backend);
	++m_repeatDone;
	if (m_repeatDone < m_repeatCount) {
		const double due = m_repeatPeriodMs * m_repeatDone;
		const double left = due - m_repeatClock.nsecsElapsed() / 1e6;
		m_repeatTimer.start(std::max(1, (int) std::lround(left)));
	}
}

void PainterGL::dequeueNewest() {
	QMutexLocker locker(&m_mutex);
	while (!m_queue.isEmpty()) {
		uint32_t* buffer = m_queue.dequeue();
		if (m_buffer) {
			m_free.append(m_buffer);
		}
		m_buffer = buffer;
	}
}

void PainterGL::dequeueAll(bool keep) {
	QMutexLocker locker(&m_mutex);
	uint32_t* buffer = nullptr;
	while (!m_queue.isEmpty()) {
		buffer = m_queue.dequeue();
		if (keep) {
			if (m_buffer && buffer) {
				m_free.append(m_buffer);
				m_buffer = buffer;
			}
		} else if (buffer) {
			m_free.append(buffer);
		}
	}
	if (m_buffer && !keep) {
		m_free.append(m_buffer);
		m_buffer = nullptr;
	}
}

void PainterGL::setVideoProxy(std::shared_ptr<VideoProxy> proxy) {
	m_videoProxy = proxy;
}

void PainterGL::interrupt() {
	m_interrupter.interrupt(m_context);
}

void PainterGL::setShaders(struct VDir* dir) {
	if (!supportsShaders()) {
		return;
	}
#if defined(BUILD_GLES2) || defined(BUILD_GLES3)
	if (!m_started) {
		makeCurrent();
	}

	if (m_shader.passes) {
		mGLES2ShaderDetach(reinterpret_cast<mGLES2Context*>(m_backend));
		mGLES2ShaderFree(&m_shader);
	}
	if (mGLES2ShaderLoad(&m_shader, dir)) {
		mGLES2ShaderAttach(reinterpret_cast<mGLES2Context*>(m_backend), static_cast<mGLES2Shader*>(m_shader.passes), m_shader.nPasses);
	}

	if (!m_started) {
		m_gl->doneCurrent();
	}
#endif
}

void PainterGL::clearShaders() {
	if (!supportsShaders()) {
		return;
	}
#if defined(BUILD_GLES2) || defined(BUILD_GLES3)
	if (!m_started) {
		makeCurrent();
	}

	if (m_shader.passes) {
		mGLES2ShaderDetach(reinterpret_cast<mGLES2Context*>(m_backend));
		mGLES2ShaderFree(&m_shader);
	}

	if (!m_started) {
		m_gl->doneCurrent();
	}
#endif
}

VideoShader* PainterGL::shaders() {
	return &m_shader;
}

int PainterGL::glTex() {
#if defined(BUILD_GLES2) || defined(BUILD_GLES3)
	if (supportsShaders()) {
		mGLES2Context* gl2Backend = reinterpret_cast<mGLES2Context*>(m_backend);
		return gl2Backend->tex;
	}
#endif
#ifdef BUILD_GL
	mGLContext* glBackend = reinterpret_cast<mGLContext*>(m_backend);
	return glBackend->tex[0];
#else
	return -1;
#endif
}

QOpenGLContext* PainterGL::shareContext() {
	if (m_widget) {
		return m_widget->context();
	} else {
		return m_gl.get();
	}
}


void PainterGL::linkCapture() {
#if defined(BUILD_GLES3)
	// (only with the OpenGL renderer: then a video proxy feeds it in this thread)
	if (!m_videoProxy || !m_context || !m_supportsShaders || !m_started || !m_gl) {
		return;
	}
	if (m_link) {
		linkCollect();
	}
	uint64_t frame = 0;
	// (the first player's window only: in multiplayer the others never send to the 3DS)
	if (!m_context->isLinkPort() || !Link::Mgba::WantsGLFrame(frame)) {
		return;
	}
	if (QOpenGLContext::currentContext() != m_gl.get() || !m_gl->isValid()) {
		return;
	}
	if (!m_link) {
		m_link = std::make_unique<LinkReadback>();
	}
	LinkReadback& l = *m_link;
	QOpenGLExtraFunctions* f = m_gl->extraFunctions();
	if (!f) {
		return;
	}
	if (!l.checked) {
		l.checked = true;
		// glBlitFramebuffer, pixel buffer objects and fences: OpenGL 3.0 / OpenGL ES 3.0
		// (fences: desktop OpenGL 3.2 or ARB_sync - a 3.0/3.1 driver would leave them null)
		const QSurfaceFormat fmt = m_gl->format();
		l.usable = m_gl->isOpenGLES() ? fmt.majorVersion() >= 3
		                              : (fmt.version() >= qMakePair(3, 2) || m_gl->hasExtension("GL_ARB_sync"));
		if (!l.usable) {
			return;
		}
		f->glGenFramebuffers(2, l.fbo);
		f->glGenRenderbuffers(1, &l.rb);
		f->glGenBuffers(LinkReadback::kSlots, l.pbo);
		GLint prevRb = 0, prevFb = 0, prevPack = 0;
		f->glGetIntegerv(GL_RENDERBUFFER_BINDING, &prevRb);
		f->glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevFb);
		f->glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prevPack);
		f->glBindRenderbuffer(GL_RENDERBUFFER, l.rb);
		f->glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, LinkReadback::kW, LinkReadback::kH);
		f->glBindFramebuffer(GL_DRAW_FRAMEBUFFER, l.fbo[1]);
		f->glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, l.rb);
		l.usable = f->glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
		for (int i = 0; i < LinkReadback::kSlots; ++i) {
			f->glBindBuffer(GL_PIXEL_PACK_BUFFER, l.pbo[i]);
			f->glBufferData(GL_PIXEL_PACK_BUFFER, LinkReadback::kW * LinkReadback::kH * 4, nullptr, GL_STREAM_READ);
		}
		f->glBindBuffer(GL_PIXEL_PACK_BUFFER, prevPack);
		f->glBindFramebuffer(GL_DRAW_FRAMEBUFFER, prevFb);
		f->glBindRenderbuffer(GL_RENDERBUFFER, prevRb);
	}
	if (!l.usable) {
		return;
	}
	const QSize dims = m_context->screenDimensions();
	const int scale = dims.width() / LinkReadback::kW;
	const int tex = glTex();
	if (tex <= 0 || scale < 1 || dims.width() != LinkReadback::kW * scale || dims.height() != LinkReadback::kH * scale) {
		return;
	}

	GLint prevRead = 0, prevDraw = 0, prevPack = 0, prevAlign = 4, prevRowLength = 0;
	f->glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevRead);
	f->glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw);
	f->glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prevPack);
	f->glGetIntegerv(GL_PACK_ALIGNMENT, &prevAlign);
	f->glGetIntegerv(GL_PACK_ROW_LENGTH, &prevRowLength);
	const GLboolean scissor = f->glIsEnabled(GL_SCISSOR_TEST);

	f->glBindFramebuffer(GL_READ_FRAMEBUFFER, l.fbo[0]);
	f->glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
	if (f->glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
		const int slot = l.seq % LinkReadback::kSlots;
		if (l.fence[slot]) {
			// (not collected yet - the GPU is behind: that older one is dropped)
			f->glDeleteSync(l.fence[slot]);
			l.fence[slot] = nullptr;
		}
		if (scissor) {
			f->glDisable(GL_SCISSOR_TEST);
		}
		f->glBindFramebuffer(GL_DRAW_FRAMEBUFFER, l.fbo[1]);
		f->glBlitFramebuffer(0, 0, dims.width(), dims.height(), 0, 0, LinkReadback::kW, LinkReadback::kH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
		f->glBindFramebuffer(GL_READ_FRAMEBUFFER, l.fbo[1]);
		f->glBindBuffer(GL_PIXEL_PACK_BUFFER, l.pbo[slot]);
		f->glPixelStorei(GL_PACK_ALIGNMENT, 4);
		f->glPixelStorei(GL_PACK_ROW_LENGTH, 0);
		// RGBA bytes: R in the low byte, as mGBA's color_t; row 0 is the GBA's line 0 (as in
		// the renderer's own getPixels)
		f->glReadPixels(0, 0, LinkReadback::kW, LinkReadback::kH, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
		l.fence[slot] = f->glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
		l.frame[slot] = frame;
		l.order[slot] = ++l.seq;
		if (scissor) {
			f->glEnable(GL_SCISSOR_TEST);
		}
	}
	f->glBindFramebuffer(GL_READ_FRAMEBUFFER, l.fbo[0]);
	f->glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);

	f->glPixelStorei(GL_PACK_ALIGNMENT, prevAlign);
	f->glPixelStorei(GL_PACK_ROW_LENGTH, prevRowLength);
	f->glBindBuffer(GL_PIXEL_PACK_BUFFER, prevPack);
	f->glBindFramebuffer(GL_READ_FRAMEBUFFER, prevRead);
	f->glBindFramebuffer(GL_DRAW_FRAMEBUFFER, prevDraw);
#endif
}

void PainterGL::linkCollect() {
#if defined(BUILD_GLES3)
	if (!m_link || !m_link->usable || !m_gl || QOpenGLContext::currentContext() != m_gl.get()) {
		return;
	}
	LinkReadback& l = *m_link;
	QOpenGLExtraFunctions* f = m_gl->extraFunctions();
	if (!f) {
		return;
	}
	// the newest picture the GPU has finished (never waits: timeout 0); older ones are dropped
	int ready = -1;
	for (int i = 0; i < LinkReadback::kSlots; ++i) {
		if (!l.fence[i]) {
			continue;
		}
		const GLenum r = f->glClientWaitSync(l.fence[i], GL_SYNC_FLUSH_COMMANDS_BIT, 0);
		if (r == GL_TIMEOUT_EXPIRED) {
			continue;
		}
		f->glDeleteSync(l.fence[i]);
		l.fence[i] = nullptr;
		if (r == GL_WAIT_FAILED) {
			continue;
		}
		if (ready < 0 || l.order[i] > l.order[ready]) {
			ready = i;
		}
	}
	if (ready < 0) {
		return;
	}
	// (an older one still under way would be behind this one: dropped)
	for (int i = 0; i < LinkReadback::kSlots; ++i) {
		if (l.fence[i] && l.order[i] < l.order[ready]) {
			f->glDeleteSync(l.fence[i]);
			l.fence[i] = nullptr;
		}
	}
	GLint prevPack = 0;
	f->glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prevPack);
	f->glBindBuffer(GL_PIXEL_PACK_BUFFER, l.pbo[ready]);
	const void* px = f->glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, LinkReadback::kW * LinkReadback::kH * 4, GL_MAP_READ_BIT);
	if (px) {
		Link::Mgba::SubmitGLFrame(static_cast<const uint32_t*>(px), l.frame[ready]);
		f->glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
	}
	f->glBindBuffer(GL_PIXEL_PACK_BUFFER, prevPack);
#endif
}

void PainterGL::linkFree() {
	if (!m_link) {
		return;
	}
#if defined(BUILD_GLES3)
	LinkReadback& l = *m_link;
	QOpenGLExtraFunctions* f = m_gl ? m_gl->extraFunctions() : nullptr;
	if (l.fbo[0] && f && QOpenGLContext::currentContext() == m_gl.get()) {
		for (int i = 0; i < LinkReadback::kSlots; ++i) {
			if (l.fence[i]) {
				f->glDeleteSync(l.fence[i]);
			}
		}
		f->glDeleteBuffers(LinkReadback::kSlots, l.pbo);
		f->glDeleteFramebuffers(2, l.fbo);
		f->glDeleteRenderbuffers(1, &l.rb);
	}
#endif
	m_link.reset();
}

#endif
