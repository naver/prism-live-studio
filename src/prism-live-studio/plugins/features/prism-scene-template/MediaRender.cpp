/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "MediaRender.h"

#include <QFileInfo>
#include <QPainter>
#include <QMouseEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QResizeEvent>
#include <obs-module.h>

#include <EventBus.h>
#include <IOBSThemeAPI.h>
#include <InstanceManager.h>
#include <libprism.h>

#include "liblog.h"

static const char *MODULE_NAME = "prism-scene-template";
static const QColor DEFAULT_VIDEO_BG_COLOR{30, 30, 31};
static constexpr int LOADING_ICON_SIZE = 24;

namespace {
QColor videoBackgroundColor()
{
	const auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
	if (theme) {
		const QColor color = theme->color(QStringLiteral("--bg_preview"));
		if (color.isValid())
			return color;
	}
	return DEFAULT_VIDEO_BG_COLOR;
}
}

MediaRender::MediaRender(QWidget *parent) : SceneTemplateContentView(parent)
{
	m_videoBackgroundColor = videoBackgroundColor();
	connect(pls_event_bus(), &pls::EventBus::themeChanged, this, [this](const QString &, bool) {
		m_videoBackgroundColor = videoBackgroundColor();
		update();
	});
	imageLabel = new SceneTemplateBorderLabel(this);
	imageLabel->setObjectName("imageLabel");

	auto *boxLayout = new QHBoxLayout(this);
	boxLayout->setContentsMargins(QMargins());
	boxLayout->addWidget(imageLabel);

	m_loadingLabel = new QLabel(this);
	m_loadingLabel->setObjectName("videoPreviewLoadingLabel");
	m_loadingLabel->setAlignment(Qt::AlignCenter);
	m_loadingLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
	m_loadingLabel->setAttribute(Qt::WA_StyledBackground);
	m_loadingLabel->setStyleSheet(QStringLiteral("background-color: rgba(30, 30, 31, 204);"));
	m_loadingLabel->setVisible(false);
	m_loadingLabel->setGeometry(rect());
	m_loadingAnimation = std::make_unique<PLSLoadingAnimation>(loadingStyleForCurrentTheme(), [this](const QPixmap &pix) {
		m_loadingLabel->setPixmap(pix.scaled(LOADING_ICON_SIZE, LOADING_ICON_SIZE, Qt::KeepAspectRatio, Qt::SmoothTransformation));
	});
}

MediaRender::~MediaRender() = default;

void MediaRender::setHasBorder(bool bBorder)
{
	imageLabel->setHasBorder(bBorder);
}

void MediaRender::setVideoBadgeVisible(bool visible)
{
	imageLabel->setVideoBadgeVisible(visible);
}

void MediaRender::setCachedVideoFrame(quint64 generation, const QString &videoPath, const QImage &image)
{
	if (generation != m_playbackGeneration || videoPath != m_currentVideoPath || image.isNull())
		return;

	m_currentCachedFrame = image;
	emit cachedVideoFrameReady(videoPath);
	update();
}

void MediaRender::setVideoFrame(quint64 generation, const QString &videoPath, const QVideoFrame &frame)
{
	if (generation != m_playbackGeneration || videoPath != m_currentVideoPath || !frame.isValid())
		return;

	m_currentFrame = frame;
	if (!m_hasPlaybackFirstFrame) {
		m_hasPlaybackFirstFrame = true;
		finishVideoPlayback();
		emit videoPlaybackFirstFrame(videoPath);
	}
	update();
}

void MediaRender::beginVideoPlayback(const QString &videoPath, quint64 generation)
{
	m_playbackGeneration = generation;
	m_currentVideoPath = videoPath;
	m_currentFrame = {};
	m_hasPlaybackFirstFrame = false;
	m_currentCachedFrame = {};
	if (m_loadingOverlayEnabled) {
		m_loadingLabel->setVisible(true);
		m_loadingLabel->raise();
		m_loadingAnimation->start();
	} else {
		finishVideoPlayback();
	}
	update();
}

void MediaRender::finishVideoPlayback()
{
	m_loadingAnimation->stop();
	m_loadingLabel->setVisible(false);
}

void MediaRender::showVideoPlaybackError(quint64 generation, const QString &videoPath, const QString &message)
{
	if (generation != m_playbackGeneration || videoPath != m_currentVideoPath)
		return;
	finishVideoPlayback();
	PLS_WARN(MODULE_NAME, "MediaRender video preview playback failed: file=%s, message=%s", qUtf8Printable(QFileInfo(videoPath).fileName()), qUtf8Printable(message));
	emit videoPlaybackFailed(videoPath);
}

void MediaRender::mouseReleaseEvent(QMouseEvent *event)
{
	if (event->button() == Qt::LeftButton) {
		PLS_INFO(MODULE_NAME, "MediaRender: video thumbnail clicked");
		emit clicked();
	}
}

void MediaRender::resizeEvent(QResizeEvent *event)
{
	SceneTemplateContentView::resizeEvent(event);
	m_loadingLabel->setGeometry(rect());
}

void MediaRender::showAIBadge(const QPixmap &pixmap, bool bLongAIBadge)
{
	imageLabel->showAIBadge(pixmap, bLongAIBadge);
}

void MediaRender::setLoadingOverlayEnabled(bool enabled)
{
	m_loadingOverlayEnabled = enabled;
	if (!enabled)
		finishVideoPlayback();
}

void MediaRender::clearVideoFrame()
{
	++m_playbackGeneration;
	m_currentFrame = QVideoFrame();
	m_currentVideoPath.clear();
	m_currentCachedFrame = {};
	finishVideoPlayback();
	update();
}

void MediaRender::paintEvent(QPaintEvent *event)
{
	Q_UNUSED(event)
	QPainter painter(this);
	painter.setRenderHint(QPainter::SmoothPixmapTransform);
	const QSize widgetSize = size();
	painter.fillRect(rect(), m_videoBackgroundColor);

	auto scaleMode = property("keepAspectRatioByExpanding").toBool() ? Qt::KeepAspectRatioByExpanding : Qt::KeepAspectRatio;
	if (m_currentFrame.isValid()) {
		QSize scaledSize = QSize(m_currentFrame.width(), m_currentFrame.height()).scaled(widgetSize, scaleMode);
		QRect targetRect(QPoint((width() - scaledSize.width()) / 2, (height() - scaledSize.height()) / 2), scaledSize);
		m_currentFrame.paint(&painter, targetRect, {});
		return;
	}
	if (!m_currentCachedFrame.isNull()) {
		QSize scaledSize = m_currentCachedFrame.size().scaled(widgetSize, scaleMode);
		QRect targetRect(QPoint((width() - scaledSize.width()) / 2, (height() - scaledSize.height()) / 2), scaledSize);
		painter.drawImage(targetRect, m_currentCachedFrame);
		return;
	}
	if (!m_currentVideoPath.isEmpty())
		return;

	if (m_defaultPixmap.isNull())
		m_defaultPixmap = loadModulePixmap("resources/images/Dark/scene-template/BG.png");
	const QPixmap &pixmap = m_defaultPixmap;

	if (!pixmap.isNull()) {
		QSize scaledSize = pixmap.size().scaled(widgetSize, scaleMode);
		QRect targetRect(QPoint((width() - scaledSize.width()) / 2, (height() - scaledSize.height()) / 2), scaledSize);
		painter.drawPixmap(targetRect, pixmap);
	}
}
