/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QCache>
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QSize>
#include <QString>
#include <QVideoFrame>
#include <atomic>

class QMediaPlayer;
class QVideoSink;

struct SceneTemplateMediaFrame {
	quint64 requestId = 0;
	QString path;
	QVideoFrame videoFrame;
	quint64 sequence = 0;
};

class SceneTemplateMediaFrameMailbox {
public:
	void publish(quint64 requestId, const QString &path, const QVideoFrame &videoFrame);
	void clear();
	bool takeAfter(quint64 sequence, SceneTemplateMediaFrame &frame) const;

private:
	mutable QMutex m_mutex;
	SceneTemplateMediaFrame m_latestFrame;
};

class SceneTemplateMediaWorker final : public QObject {
	Q_OBJECT

public:
	SceneTemplateMediaWorker(std::atomic<quint64> *latestRequestId, SceneTemplateMediaFrameMailbox *frameMailbox);

public slots:
	void initialize();
	void startPlayback(const QString &path, quint64 requestId);
	void stopPlayback(quint64 requestId);

signals:
	void playbackFailed(quint64 requestId, const QString &path, const QString &message);
	void cachedFirstFrameReady(quint64 requestId, const QString &path, const QImage &image);

private:
	void handleVideoFrame(const QVideoFrame &frame);
	void logOperation(const char *operation, const char *phase, const QString &targetPath, qint64 elapsedMs = -1) const;

	std::atomic<quint64> *m_latestRequestId = nullptr;
	SceneTemplateMediaFrameMailbox *m_frameMailbox = nullptr;
	QMediaPlayer *m_player = nullptr;
	QVideoSink *m_videoSink = nullptr;
	QCache<QString, QImage> m_firstFrameCache;
	QString m_currentPath;
	quint64 m_currentRequestId = 0;
};
