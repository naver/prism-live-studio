/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSObsPreviewController.h"

#include <QEvent>
#include <QTimer>
#include <QWidget>

#include <algorithm>

#include <graphics/graphics.h>

PLSObsPreviewController::PLSObsPreviewController(QWidget *previewWidget) : QObject(previewWidget), m_previewWidget(previewWidget)
{
	if (!m_previewWidget)
		return;

	m_previewWidget->setAttribute(Qt::WA_PaintOnScreen);
	m_previewWidget->setAttribute(Qt::WA_StaticContents);
	m_previewWidget->setAttribute(Qt::WA_NoSystemBackground);
	m_previewWidget->setAttribute(Qt::WA_OpaquePaintEvent);
	m_previewWidget->setAttribute(Qt::WA_DontCreateNativeAncestors);
	m_previewWidget->setAttribute(Qt::WA_NativeWindow);
	m_previewWidget->installEventFilter(this);
	QTimer::singleShot(0, this, [this]() { createDisplay(); });
}

PLSObsPreviewController::~PLSObsPreviewController()
{
	destroyDisplay();
}

void PLSObsPreviewController::setSource(obs_source_t *source)
{
	std::scoped_lock lock(m_sourceMutex);
	m_source = source ? OBSGetWeakRef(source) : OBSWeakSource{};
}

void PLSObsPreviewController::clearSource()
{
	setSource(nullptr);
}

bool PLSObsPreviewController::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == m_previewWidget) {
		switch (event->type()) {
		case QEvent::Show:
		case QEvent::Polish:
		case QEvent::WinIdChange:
			QTimer::singleShot(0, this, [this]() { createDisplay(); });
			break;
		case QEvent::Resize:
			resizeDisplay();
			break;
		default:
			break;
		}
	}
	return QObject::eventFilter(watched, event);
}

void PLSObsPreviewController::createDisplay()
{
	if (m_display || !m_previewWidget || !m_previewWidget->isVisible())
		return;

	const QSize size = m_previewWidget->size() * m_previewWidget->devicePixelRatioF();
	if (size.isEmpty())
		return;

	gs_init_data info = {};
	info.cx = size.width();
	info.cy = size.height();
	info.format = GS_BGRA;
	info.zsformat = GS_ZS_NONE;
#if defined(Q_OS_WIN)
	info.window.hwnd = reinterpret_cast<void *>(m_previewWidget->winId());
#elif defined(Q_OS_MACOS)
	info.window.view = reinterpret_cast<id>(m_previewWidget->winId());
#else
	return;
#endif

	m_display = obs_display_create(&info, 0xFF000000);
	if (m_display)
		obs_display_add_draw_callback(m_display, &PLSObsPreviewController::drawPreview, this);
}

void PLSObsPreviewController::resizeDisplay()
{
	if (!m_display || !m_previewWidget)
		return;
	const QSize size = m_previewWidget->size() * m_previewWidget->devicePixelRatioF();
	obs_display_resize(m_display, size.width(), size.height());
}

void PLSObsPreviewController::destroyDisplay()
{
	clearSource();
	if (!m_display)
		return;
	obs_display_remove_draw_callback(m_display, &PLSObsPreviewController::drawPreview, this);
	obs_display_destroy(m_display);
	m_display = nullptr;
}

void PLSObsPreviewController::drawPreview(void *data, uint32_t width, uint32_t height)
{
	if (!width || !height)
		return;
	auto *controller = static_cast<PLSObsPreviewController *>(data);
	OBSWeakSource weakSource;
	{
		std::scoped_lock lock(controller->m_sourceMutex);
		weakSource = controller->m_source;
	}
	OBSSource source = weakSource ? OBSGetStrongRef(weakSource) : OBSSource{};
	if (!source)
		return;

	const uint32_t sourceWidth = std::max(obs_source_get_width(source), 1u);
	const uint32_t sourceHeight = std::max(obs_source_get_height(source), 1u);
	const float scale = std::min(width / float(sourceWidth), height / float(sourceHeight));
	const int scaledWidth = int(sourceWidth * scale);
	const int scaledHeight = int(sourceHeight * scale);
	const int x = (int(width) - scaledWidth) / 2;
	const int y = (int(height) - scaledHeight) / 2;

	gs_viewport_push();
	gs_projection_push();
	const bool previousLinearSrgb = gs_set_linear_srgb(true);
	gs_ortho(0.0f, float(sourceWidth), 0.0f, float(sourceHeight), -100.0f, 100.0f);
	gs_set_viewport(x, y, scaledWidth, scaledHeight);
	obs_source_video_render(source);
	gs_set_linear_srgb(previousLinearSrgb);
	gs_projection_pop();
	gs_viewport_pop();
}
