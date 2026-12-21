/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "SceneTemplateMediaManage.h"

#include <QFileInfo>

#include "SceneTemplateMediaWorker.h"

namespace {
SceneTemplateMediaManage *s_createdInstance = nullptr;
}

SceneTemplateMediaManage::SceneTemplateMediaManage(QObject *parent) : QObject(parent), m_frameMailbox(std::make_unique<SceneTemplateMediaFrameMailbox>())
{
	s_createdInstance = this;
	m_mediaThread.setObjectName(QStringLiteral("SceneTemplateMediaThread"));
	m_mediaWorker = new SceneTemplateMediaWorker(&m_latestPlaybackRequestId, m_frameMailbox.get());
	m_mediaWorker->moveToThread(&m_mediaThread);
	connect(&m_mediaThread, &QThread::started, m_mediaWorker, &SceneTemplateMediaWorker::initialize);
	connect(&m_mediaThread, &QThread::finished, m_mediaWorker, &QObject::deleteLater);
	connect(this, &SceneTemplateMediaManage::playbackRequested, m_mediaWorker, &SceneTemplateMediaWorker::startPlayback, Qt::QueuedConnection);
	connect(this, &SceneTemplateMediaManage::playbackStopRequested, m_mediaWorker, &SceneTemplateMediaWorker::stopPlayback, Qt::QueuedConnection);
	connect(m_mediaWorker, &SceneTemplateMediaWorker::playbackFailed, this,
		[this](quint64 requestId, const QString &path, const QString &message) { handlePlaybackFailed(requestId, path, message); }, Qt::QueuedConnection);
	connect(m_mediaWorker, &SceneTemplateMediaWorker::cachedFirstFrameReady, this,
		[this](quint64 requestId, const QString &path, const QImage &image) { handleCachedFirstFrame(requestId, path, image); }, Qt::QueuedConnection);
	connect(&m_frameDeliveryTimer, &QTimer::timeout, this, [this]() { deliverLatestFrame(); });
	m_frameDeliveryTimer.setInterval(33);
	m_mediaThread.start();
}

SceneTemplateMediaManage *SceneTemplateMediaManage::instance()
{
	static SceneTemplateMediaManage manage;
	return &manage;
}

SceneTemplateMediaManage *SceneTemplateMediaManage::instanceIfCreated()
{
	return s_createdInstance;
}

SceneTemplateMediaManage::~SceneTemplateMediaManage()
{
	finalizeShutdown();
	if (s_createdInstance == this)
		s_createdInstance = nullptr;
}

void SceneTemplateMediaManage::beginShutdown()
{
	if (!m_lifecycleState.beginShutdown())
		return;
	++m_activePlaybackRequestId;
	m_latestPlaybackRequestId.store(m_activePlaybackRequestId, std::memory_order_relaxed);
	m_frameDeliveryTimer.stop();
	m_frameMailbox->clear();
	if (m_activeVideoView)
		m_activeVideoView->clearVideoFrame();
	m_activeVideoView.clear();
	m_mediaThread.quit();
}

void SceneTemplateMediaManage::finalizeShutdown()
{
	beginShutdown();
	if (m_mediaThread.isRunning())
		m_mediaThread.wait();
	m_mediaWorker = nullptr;
	clearViewCache();
}

MediaRender *SceneTemplateMediaManage::getVideoViewByPath(const QString &videoPath)
{
	if (auto video = videoViewCache.value(videoPath); video)
		return video;
	auto *videoView = new MediaRender;
	videoViewCache.insert(videoPath, videoView);
	return videoView;
}

SceneTemplateImageView *SceneTemplateMediaManage::getImageViewByPath(const QString &imagePath)
{
	if (auto image = imageViewCache.value(imagePath); image)
		return image;
	auto *imageView = new SceneTemplateImageView;
	imageView->updateImagePath(imagePath);
	imageViewCache.insert(imagePath, imageView);
	return imageView;
}

QMap<QString, SceneTemplateImageView *> SceneTemplateMediaManage::getImageViewCache() const
{
	QMap<QString, SceneTemplateImageView *> result;
	for (auto it = imageViewCache.cbegin(); it != imageViewCache.cend(); ++it) {
		if (it.value())
			result.insert(it.key(), it.value());
	}
	return result;
}

void SceneTemplateMediaManage::clearViewCache()
{
	videoViewCache.clear();
	imageViewCache.clear();
}

void SceneTemplateMediaManage::startPlayVideo(const QString &videoPath, MediaRender *videoView)
{
	if (m_lifecycleState.isShuttingDown() || !videoView || videoPath.isEmpty())
		return;
	if (m_activeVideoView == videoView && videoView->currentVideoPath() == videoPath && m_frameDeliveryTimer.isActive())
		return;
	if (m_activeVideoView && m_activeVideoView != videoView)
		m_activeVideoView->clearVideoFrame();
	const quint64 requestId = ++m_activePlaybackRequestId;
	m_latestPlaybackRequestId.store(requestId, std::memory_order_relaxed);
	m_activeVideoView = videoView;
	m_frameMailbox->clear();
	m_frameDeliveryTimer.start();
	videoView->beginVideoPlayback(videoPath, requestId);
	emit playbackRequested(videoPath, requestId);
}

void SceneTemplateMediaManage::stopPlayVideo(MediaRender *videoView)
{
	if (!videoView)
		return;
	if (m_activeVideoView == videoView) {
		const quint64 requestId = ++m_activePlaybackRequestId;
		m_latestPlaybackRequestId.store(requestId, std::memory_order_relaxed);
		m_activeVideoView.clear();
		m_frameDeliveryTimer.stop();
		m_frameMailbox->clear();
		emit playbackStopRequested(requestId);
	}
	videoView->clearVideoFrame();
}

void SceneTemplateMediaManage::deliverLatestFrame()
{
	if (!m_activeVideoView)
		return;
	SceneTemplateMediaFrame frame;
	if (!m_frameMailbox->takeAfter(m_frameMailboxSequence, frame))
		return;
	m_frameMailboxSequence = frame.sequence;
	if (frame.requestId == m_activePlaybackRequestId && frame.requestId == m_latestPlaybackRequestId.load(std::memory_order_relaxed))
		m_activeVideoView->setVideoFrame(frame.requestId, frame.path, frame.videoFrame);
}

void SceneTemplateMediaManage::handleCachedFirstFrame(quint64 requestId, const QString &path, const QImage &image)
{
	if (requestId != m_activePlaybackRequestId || requestId != m_latestPlaybackRequestId.load(std::memory_order_relaxed) || !m_activeVideoView)
		return;
	m_activeVideoView->setCachedVideoFrame(requestId, path, image);
}

void SceneTemplateMediaManage::handlePlaybackFailed(quint64 requestId, const QString &path, const QString &message)
{
	if (requestId != m_activePlaybackRequestId || requestId != m_latestPlaybackRequestId.load(std::memory_order_relaxed) || !m_activeVideoView)
		return;
	m_frameDeliveryTimer.stop();
	m_frameMailbox->clear();
	m_activeVideoView->showVideoPlaybackError(requestId, path, message);
}

bool SceneTemplateMediaManage::isVideoType(const QString &path)
{
	QFileInfo fi(path);
	if (fi.fileName().isEmpty())
		return false;
	static const QStringList videoExts = {"mp4", "webm"};
	return videoExts.contains(fi.suffix().toLower());
}

bool SceneTemplateMediaManage::isImageType(const QString &path)
{
	QFileInfo fi(path);
	if (fi.fileName().isEmpty())
		return false;
	static const QStringList imageExts = {"bmp", "jpg", "png"};
	return imageExts.contains(fi.suffix().toLower());
}
