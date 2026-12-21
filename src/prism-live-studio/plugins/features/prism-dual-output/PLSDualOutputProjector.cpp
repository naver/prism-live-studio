/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSDualOutputProjector.h"

#include <cmath>

#include <obs.hpp>
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <display-helpers.hpp>
#include <util/config-file.h>

#include <qaction.h>
#include <qevent.h>
#include <qguiapplication.h>
#include <qicon.h>
#include <qmenu.h>
#include <qscreen.h>
#include <qwindow.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
QString frontendText(const char *key, const char *fallback)
{
	const char *text = obs_frontend_get_locale_string(key);
	return (text && *text) ? QString::fromUtf8(text) : QString::fromUtf8(fallback);
}
}

QString PLSDualOutputProjector::formatMonitor(int index, const QScreen *screen)
{
	QString name = screen->name().simplified();
	if (name.isEmpty())
		name = QStringLiteral("%1 %2").arg(frontendText("Display", "Display"), QString::number(index + 1));
	const QRect geometry = screen->geometry();
	const qreal ratio = screen->devicePixelRatio();
	// The frontend rounds physical sizes to even values; keep the exact same text.
	const int width = int(std::round(double(geometry.width()) * ratio * 0.5) * 2);
	const int height = int(std::round(double(geometry.height()) * ratio * 0.5) * 2);
	return QStringLiteral("%1: %2x%3 @ %4,%5").arg(name, QString::number(width), QString::number(height), QString::number(geometry.x()), QString::number(geometry.y()));
}

PLSDualOutputProjector::PLSDualOutputProjector(obs_canvas_t *canvas, int monitor) : OBSQTDisplay(nullptr, Qt::Window)
{
	if (canvas)
		m_canvas = obs_canvas_get_ref(canvas);

	setObjectName(QStringLiteral("dualOutputProjectorWindow"));

	// Same user-config seed the frontend projectors use.
	if (config_t *config = obs_frontend_get_user_config(); config)
		m_alwaysOnTop = config_get_bool(config, "BasicWindow", "ProjectorAlwaysOnTop");
	if (m_alwaysOnTop)
		setWindowFlags(windowFlags() | Qt::WindowStaysOnTopHint);

	// Same marker the frontend sets so display-affinity handling can skip projectors.
	if (windowHandle())
		windowHandle()->setProperty("isOBSProjectorWindow", true);
	setWindowIcon(QIcon(QStringLiteral(":/res/images/PRISMLiveStudioIcon.svg")));

	setAttribute(Qt::WA_DeleteOnClose, true);
	setAttribute(Qt::WA_QuitOnClose, false); // projectors never keep the app alive

	auto escape = new QAction(this);
	escape->setObjectName(QStringLiteral("dualOutputProjectorEscapeAction"));
	escape->setShortcut(Qt::Key_Escape);
	addAction(escape);
	connect(escape, &QAction::triggered, this, &QWidget::close);

	connect(this, &OBSQTDisplay::DisplayCreated, this, [this]() {
		m_callbackAdded = false;
		if (!GetDisplay())
			return;
		obs_display_add_draw_callback(GetDisplay(), drawProjector, this);
		obs_display_set_background_color(GetDisplay(), 0x000000);
		m_callbackAdded = true;
	});
	// The frontend closes fullscreen projectors when THEIR screen disappears - match
	// by identity, not by index count (unplugging monitor 0 of three must not close a
	// projector on monitor 2, and unplugging the projector's own screen must).
	connect(qApp, &QGuiApplication::screenRemoved, this, [this](QScreen *removed) {
		if (m_monitor >= 0 && removed == screen())
			close();
	});

	if (monitor == -1)
		resize(270, 480); // frontend windowed default (480x270), aspect-swapped for the portrait canvas
	else
		setMonitor(monitor);
	updateTitle();

	show();
	activateWindow();
}

PLSDualOutputProjector::~PLSDualOutputProjector()
{
	detach();
	if (m_canvas) {
		obs_canvas_release(m_canvas);
		m_canvas = nullptr;
	}
}

void PLSDualOutputProjector::detach()
{
	if (m_callbackAdded && GetDisplay()) {
		obs_enter_graphics();
		obs_display_remove_draw_callback(GetDisplay(), drawProjector, this);
		obs_leave_graphics();
	}
	m_callbackAdded = false;
}

void PLSDualOutputProjector::attach()
{
	if (m_callbackAdded || !GetDisplay())
		return;
	obs_enter_graphics();
	obs_display_add_draw_callback(GetDisplay(), drawProjector, this);
	obs_leave_graphics();
	m_callbackAdded = true;
}

void PLSDualOutputProjector::setCanvas(obs_canvas_t *canvas)
{
	if (canvas == m_canvas)
		return;
	detach(); // the swap is only safe while no draw callback can be in flight
	if (m_canvas) {
		obs_canvas_release(m_canvas);
		m_canvas = nullptr;
	}
	if (canvas) {
		m_canvas = obs_canvas_get_ref(canvas);
		attach();
	}
}

void PLSDualOutputProjector::drawProjector(void *data, uint32_t cx, uint32_t cy)
{
	auto self = static_cast<PLSDualOutputProjector *>(data);
	obs_canvas_t *canvas = self->m_canvas; // only swapped while the callback is removed

	obs_video_info ovi;
	if (!canvas || !obs_canvas_get_video_info(canvas, &ovi))
		return;

	int x = 0, y = 0;
	float scale = 1.0f;
	GetScaleAndCenterPos(int(ovi.base_width), int(ovi.base_height), int(cx), int(cy), x, y, scale);
	const int newCX = int(scale * float(ovi.base_width));
	const int newCY = int(scale * float(ovi.base_height));

	gs_viewport_push();
	gs_projection_push();
	gs_ortho(0.0f, float(ovi.base_width), 0.0f, float(ovi.base_height), -100.0f, 100.0f);
	gs_set_viewport(x, y, newCX, newCY);
	obs_render_canvas_texture(canvas);
	gs_projection_pop();
	gs_viewport_pop();
}

QScreen *PLSDualOutputProjector::targetScreen() const
{
	return m_monitor > -1 ? m_screen.data() : nullptr;
}

void PLSDualOutputProjector::setMonitor(int monitor)
{
	const auto screens = QGuiApplication::screens();
	if (monitor < 0 || monitor >= screens.size())
		return;
	m_monitor = monitor;
	// Identity alongside the index: the index is only good until a screen is unplugged.
	m_screen = screens[monitor];
	setGeometry(screens[monitor]->geometry());
	showFullScreen();
	updateHideCursor();
}

void PLSDualOutputProjector::updateHideCursor()
{
	if (m_monitor == -1)
		return;
	bool hideCursor = false;
	if (config_t *config = obs_frontend_get_user_config(); config)
		hideCursor = config_get_bool(config, "BasicWindow", "HideProjectorCursor");
	setCursor(hideCursor ? Qt::BlankCursor : Qt::ArrowCursor);
}

void PLSDualOutputProjector::updateTitle()
{
	// Old-PRISM parity: the vertical preview projector carries the SAME title as the
	// horizontal preview projector (UpdateProjectorTitle has no vertical variant),
	// expressed with the current frontend's title keys ("Projector - Preview").
	setWindowTitle(frontendText("Projector.Title", "Projector") + QStringLiteral(" - ") + frontendText("StudioMode.Preview", "Preview"));
}

void PLSDualOutputProjector::mousePressEvent(QMouseEvent *event)
{
	OBSQTDisplay::mousePressEvent(event);
	if (event->button() != Qt::RightButton)
		return;

	// Same menu the frontend projector shows: fullscreen monitors, windowed /
	// resize-to-content, always-on-top, close.
	QMenu popup(this);
	popup.setObjectName(QStringLiteral("dualOutputProjectorMenu"));

	QMenu *fullscreenMenu = popup.addMenu(frontendText("Fullscreen", "Fullscreen"));
	fullscreenMenu->setObjectName(QStringLiteral("dualOutputProjectorFullscreenMenu"));
	const auto screens = QGuiApplication::screens();
	for (int i = 0; i < screens.size(); i++) {
		QAction *action = fullscreenMenu->addAction(formatMonitor(i, screens[i]));
		action->setObjectName(QStringLiteral("dualOutputProjectorMonitorAction"));
		connect(action, &QAction::triggered, this, [this, i]() { openFullScreen(i); });
	}

	if (m_monitor > -1) {
		QAction *windowed = popup.addAction(frontendText("Windowed", "Windowed"));
		windowed->setObjectName(QStringLiteral("dualOutputProjectorWindowedAction"));
		connect(windowed, &QAction::triggered, this, [this]() { openWindowed(); });
	} else if (!isMaximized()) {
		QAction *fit = popup.addAction(frontendText("Projector.ResizeWindowToContent", "Resize window to content"));
		fit->setObjectName(QStringLiteral("dualOutputProjectorResizeAction"));
		connect(fit, &QAction::triggered, this, [this]() { resizeToContent(); });
	}

	QAction *alwaysOnTop = popup.addAction(frontendText("Basic.MainMenu.View.AlwaysOnTop", "Always On Top"));
	alwaysOnTop->setObjectName(QStringLiteral("dualOutputProjectorAlwaysOnTopAction"));
	alwaysOnTop->setCheckable(true);
	alwaysOnTop->setChecked(m_alwaysOnTop);
	connect(alwaysOnTop, &QAction::toggled, this, [this](bool checked) { applyAlwaysOnTop(checked); });

	QAction *closeAction = popup.addAction(frontendText("Close", "Close"));
	closeAction->setObjectName(QStringLiteral("dualOutputProjectorCloseAction"));
	connect(closeAction, &QAction::triggered, this, &QWidget::close);

	popup.exec(QCursor::pos());
}

void PLSDualOutputProjector::openFullScreen(int monitor)
{
	if (!isFullScreen())
		m_previousGeometry = geometry();
	setMonitor(monitor);
	updateTitle();
}

void PLSDualOutputProjector::openWindowed()
{
	// Literal frontend sequence (fullscreen -> normal) so Qt fully drops the
	// fullscreen state before the geometry restore.
	showFullScreen();
	showNormal();
	setCursor(Qt::ArrowCursor);

	if (!m_previousGeometry.isNull())
		setGeometry(m_previousGeometry);
	else
		resize(270, 480); // same portrait default as the constructor

	m_monitor = -1;
	m_screen = nullptr; // windowed: no screen is claimed any more
	updateTitle();
}

void PLSDualOutputProjector::resizeToContent()
{
	obs_video_info ovi;
	if (!m_canvas || !obs_canvas_get_video_info(m_canvas, &ovi))
		return;
	int x = 0, y = 0;
	float scale = 1.0f;
	const QSize current = size();
	GetScaleAndCenterPos(int(ovi.base_width), int(ovi.base_height), current.width(), current.height(), x, y, scale);
	resize(current.width() - x * 2, current.height() - y * 2);
}

void PLSDualOutputProjector::applyAlwaysOnTop(bool enable)
{
	m_alwaysOnTop = enable;
#ifdef _WIN32
	// Native z-order change like the frontend's SetAlwaysOnTop: no window recreation,
	// no flicker (Qt's WindowStaysOnTopHint would hide + reshow the window).
	SetWindowPos(reinterpret_cast<HWND>(winId()), enable ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
#else
	setWindowFlag(Qt::WindowStaysOnTopHint, enable);
	show();
#endif
}
