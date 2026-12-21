/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "SceneTemplateMediaWorker.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QMediaPlayer>
#include <QMutexLocker>
#include <QThread>
#include <QUrl>
#include <QVideoFrame>
#include <QVideoSink>

#include "liblog.h"

namespace {
static const char *MODULE_NAME = "prism-scene-template";
const QSize MAX_FRAME_SIZE(1280, 720);
constexpr qsizetype FIRST_FRAME_CACHE_CAPACITY_KIB = 32 * 1024;
} // namespace

void SceneTemplateMediaFrameMailbox::publish(quint64 requestId, const QString &path, const QVideoFrame &videoFrame)
{
	QMutexLocker lock(&m_mutex);
	m_latestFrame.requestId = requestId;
	m_latestFrame.path = path;
	m_latestFrame.videoFrame = videoFrame;
	++m_latestFrame.sequence;
}

void SceneTemplateMediaFrameMailbox::clear()
{
	QMutexLocker lock(&m_mutex);
	m_latestFrame.requestId = 0;
	m_latestFrame.path.clear();
	m_latestFrame.videoFrame = QVideoFrame();
	++m_latestFrame.sequence;
}

bool SceneTemplateMediaFrameMailbox::takeAfter(quint64 sequence, SceneTemplateMediaFrame &frame) const
{
	QMutexLocker lock(&m_mutex);
	if (m_latestFrame.sequence <= sequence || !m_latestFrame.videoFrame.isValid())
		return false;
	frame = m_latestFrame;
	return true;
}

SceneTemplateMediaWorker::SceneTemplateMediaWorker(std::atomic<quint64> *latestRequestId, SceneTemplateMediaFrameMailbox *frameMailbox)
	: m_latestRequestId(latestRequestId), m_frameMailbox(frameMailbox), m_firstFrameCache(FIRST_FRAME_CACHE_CAPACITY_KIB)
{
}

void SceneTemplateMediaWorker::initialize()
{
	m_player = new QMediaPlayer(this);
	m_videoSink = new QVideoSink(this);
	m_player->setVideoOutput(m_videoSink);
	connect(m_videoSink, &QVideoSink::videoFrameChanged, this, &SceneTemplateMediaWorker::handleVideoFrame);
	connect(m_player, &QMediaPlayer::errorOccurred, this, [this](QMediaPlayer::Error, const QString &message) {
		if (m_currentRequestId == m_latestRequestId->load(std::memory_order_relaxed) && m_player->source().toLocalFile() == m_currentPath)
			emit playbackFailed(m_currentRequestId, m_currentPath, message);
	});
}

void SceneTemplateMediaWorker::startPlayback(const QString &path, quint64 requestId)
{
	if (!m_player || !m_latestRequestId || requestId != m_latestRequestId->load(std::memory_order_relaxed))
		return;
	if (const auto *cachedFrame = m_firstFrameCache.object(path))
		emit cachedFirstFrameReady(requestId, path, *cachedFrame);

	// Invalidate the old source before stopping/replacing it. Frames emitted during the
	// transition must not be published under the incoming request's identity.
	m_currentRequestId = 0;
	m_currentPath.clear();
	logOperation("stop", "begin", path);
	QElapsedTimer operationTimer;
	operationTimer.start();
	m_player->stop();
	logOperation("stop", "end", path, operationTimer.elapsed());
	if (requestId != m_latestRequestId->load(std::memory_order_relaxed))
		return;

	logOperation("setSource", "begin", path);
	operationTimer.restart();
	m_player->setSource(QUrl::fromLocalFile(path));
	logOperation("setSource", "end", path, operationTimer.elapsed());
	if (requestId != m_latestRequestId->load(std::memory_order_relaxed))
		return;

	m_currentRequestId = requestId;
	m_currentPath = path;
	m_player->setLoops(-1);
	if (requestId != m_latestRequestId->load(std::memory_order_relaxed))
		return;
	logOperation("play", "begin", path);
	operationTimer.restart();
	m_player->play();
	logOperation("play", "end", path, operationTimer.elapsed());
}

void SceneTemplateMediaWorker::stopPlayback(quint64 requestId)
{
	if (!m_player || !m_latestRequestId || requestId != m_latestRequestId->load(std::memory_order_relaxed))
		return;

	// A stop request invalidates all frames from the previous source immediately.
	m_currentRequestId = 0;
	m_currentPath.clear();
	logOperation("stop", "begin", QString());
	QElapsedTimer operationTimer;
	operationTimer.start();
	m_player->stop();
	logOperation("stop", "end", QString(), operationTimer.elapsed());
	logOperation("setSource", "begin", QString());
	operationTimer.restart();
	m_player->setSource(QUrl());
	logOperation("setSource", "end", QString(), operationTimer.elapsed());
}

void SceneTemplateMediaWorker::handleVideoFrame(const QVideoFrame &frame)
{
	if (!frame.isValid() || !m_latestRequestId || !m_currentRequestId || m_currentRequestId != m_latestRequestId->load(std::memory_order_relaxed))
		return;
	m_frameMailbox->publish(m_currentRequestId, m_currentPath, frame);
	if (m_firstFrameCache.contains(m_currentPath))
		return;

	// Convert only one frame per video for the bounded first-frame cache. Keep the
	// live preview path on QVideoFrame so playback frames avoid repeated CPU conversion.
	QImage image = frame.toImage();
	if (image.isNull() || m_currentRequestId != m_latestRequestId->load(std::memory_order_relaxed))
		return;
	if (image.width() > MAX_FRAME_SIZE.width() || image.height() > MAX_FRAME_SIZE.height())
		image = image.scaled(MAX_FRAME_SIZE, Qt::KeepAspectRatio, Qt::FastTransformation);
	const qsizetype imageCostKiB = (image.sizeInBytes() + 1023) / 1024;
	if (imageCostKiB <= 0 || imageCostKiB > m_firstFrameCache.maxCost())
		return;
	const quint64 requestId = m_currentRequestId;
	const QString path = m_currentPath;
	if (m_firstFrameCache.insert(path, new QImage(image), imageCostKiB))
		emit cachedFirstFrameReady(requestId, path, image);
}

void SceneTemplateMediaWorker::logOperation(const char *operation, const char *phase, const QString &targetPath, qint64 elapsedMs) const
{
	PLS_INFO(MODULE_NAME, "video player operation: operation=%s, phase=%s, current_file=%s, target_file=%s, frame=QVideoFrame, elapsed_ms=%lld, thread_id=%p", operation, phase,
		 qUtf8Printable(QFileInfo(m_currentPath).fileName()), qUtf8Printable(QFileInfo(targetPath).fileName()), static_cast<long long>(elapsedMs), QThread::currentThreadId());
}
