/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QImage>
#include <QObject>

#include <atomic>

#include <graphics/graphics.h>
#include <obs.hpp>

class PLSSourceSnapshot : public QObject {
	Q_OBJECT

public:
	explicit PLSSourceSnapshot(obs_source_t *source, QObject *parent = nullptr);
	~PLSSourceSnapshot() override;

	void start();
	void cancel();

signals:
	void completed(bool ok, const QImage &image);

private:
	static void tick(void *data, float seconds);
	void capture();
	void stageTexture();
	QImage copyImage();
	void finish(bool ok, const QImage &image, bool inGraphicsContext);
	void destroyGraphicsObjects();

	OBSWeakSource m_source;
	gs_texrender_t *m_textureRender = nullptr;
	gs_stagesurf_t *m_stageSurface = nullptr;
	uint32_t m_width = 0;
	uint32_t m_height = 0;
	int m_stage = 0;
	std::atomic_bool m_registered = false;
};
