/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once
#include <QObject>
#include <QMap>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <atomic>
#include <memory>

#include "SceneTemplateModel.h"
#include "SceneTemplateMediaLifecycleState.h"
#include "SceneTemplateWidgets.h"
#include "MediaRender.h"

class SceneInstallButton;
class SceneTemplateMediaFrameMailbox;
class SceneTemplateMediaWorker;

// Port of PLSSceneTemplateMediaManage: manages video/image view caches and video playback.
class SceneTemplateMediaManage : public QObject {
	Q_OBJECT

public:
	explicit SceneTemplateMediaManage(QObject *parent = nullptr);
	~SceneTemplateMediaManage() override;

	static SceneTemplateMediaManage *instance();
	static SceneTemplateMediaManage *instanceIfCreated();

	void beginShutdown();
	void finalizeShutdown();

	MediaRender *getVideoViewByPath(const QString &videoPath);
	SceneTemplateImageView *getImageViewByPath(const QString &imagePath);
	QMap<QString, SceneTemplateImageView *> getImageViewCache() const;
	void clearViewCache();

	void startPlayVideo(const QString &videoPath, MediaRender *videoView);
	void stopPlayVideo(MediaRender *videoView);

	bool isVideoType(const QString &path);
	bool isImageType(const QString &path);

signals:
	// Emitted when user requests template install; plugin-main.cpp connects this to perform the actual install.
	void installRequested(const SceneTemplateItem &item, SceneInstallButton *button);
	void playbackRequested(const QString &path, quint64 requestId);
	void playbackStopRequested(quint64 requestId);

private:
	void handleCachedFirstFrame(quint64 requestId, const QString &path, const QImage &image);
	void deliverLatestFrame();
	void handlePlaybackFailed(quint64 requestId, const QString &path, const QString &message);

	QThread m_mediaThread;
	SceneTemplateMediaWorker *m_mediaWorker = nullptr;
	std::unique_ptr<SceneTemplateMediaFrameMailbox> m_frameMailbox;
	std::atomic<quint64> m_latestPlaybackRequestId{0};
	QPointer<MediaRender> m_activeVideoView;
	QTimer m_frameDeliveryTimer;
	quint64 m_activePlaybackRequestId = 0;
	quint64 m_frameMailboxSequence = 0;

	// QPointer, not a raw pointer: entries reference widgets that get reparented into a layout
	// (addWidget()) and are ultimately owned by Qt's parent-child tree, not by this singleton.
	// If the owning widget tree is ever destroyed, the QPointer self-nulls instead of dangling.
	QMap<QString, QPointer<MediaRender>> videoViewCache;
	QMap<QString, QPointer<SceneTemplateImageView>> imageViewCache;
	SceneTemplateMediaLifecycleState m_lifecycleState;
};

#define PLS_SCENE_TEMPLATE_MEDIA_MANAGE SceneTemplateMediaManage::instance()
