/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QColor>
#include <QPixmap>
#include <QImage>
#include <QVideoFrame>
#include <QLabel>
#include <memory>

#include "SceneTemplateWidgets.h"
#include "SceneTemplateHelpers.h"

// Renders video frames delivered by the scene-template media worker.
class MediaRender : public SceneTemplateContentView {
	Q_OBJECT
public:
	explicit MediaRender(QWidget *parent = nullptr);
	~MediaRender() override;

	QString currentVideoPath() const { return m_currentVideoPath; }

	void setHasBorder(bool bBorder);
	void setVideoBadgeVisible(bool visible);
	void showAIBadge(const QPixmap &pixmap, bool bLongAIBadge);
	void setLoadingOverlayEnabled(bool enabled);
	void beginVideoPlayback(const QString &videoPath, quint64 generation);
	void setCachedVideoFrame(quint64 generation, const QString &videoPath, const QImage &image);
	void setVideoFrame(quint64 generation, const QString &videoPath, const QVideoFrame &frame);
	void finishVideoPlayback();
	void showVideoPlaybackError(quint64 generation, const QString &videoPath, const QString &message);

	// Clears the last decoded frame so the view shows the default background instead of a stale frame.
	void clearVideoFrame();

signals:
	void clicked();
	void cachedVideoFrameReady(const QString &path);
	void videoPlaybackFirstFrame(const QString &path);
	void videoPlaybackFailed(const QString &path);

protected:
	void paintEvent(QPaintEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;

private:
	QColor m_videoBackgroundColor;
	QString m_currentVideoPath;
	QVideoFrame m_currentFrame;
	QImage m_currentCachedFrame;
	quint64 m_playbackGeneration = 0;
	bool m_hasPlaybackFirstFrame = false;
	QPixmap m_defaultPixmap;
	QLabel *m_loadingLabel = nullptr;
	std::unique_ptr<PLSLoadingAnimation> m_loadingAnimation;
	bool m_loadingOverlayEnabled = true;
	SceneTemplateBorderLabel *imageLabel;
};
