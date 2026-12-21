/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSLoadingAnimation.h"

#include <liblog.h>
#include <libutils-api.h>

#include <array>

static const char *MODULE_NAME = "libprism";

namespace {
QString loadingFramePath(PLSLoadingAnimation::Style style, int frame /*0-based*/)
{
	int num = frame + 1;
	return style == PLSLoadingAnimation::Style::Black ? QStringLiteral("images/black-loading-%1.svg").arg(num)
							   : QStringLiteral("images/loading-%1.svg").arg(num);
}
}

PLSLoadingAnimation::PLSLoadingAnimation(std::function<void(int)> onFrame, int frameCount, int intervalMs)
	: m_frameCount(frameCount > 0 ? frameCount : 1), m_intervalMs(intervalMs > 0 ? intervalMs : IntervalMs), m_onFrame(std::move(onFrame))
{
	QObject::connect(&m_timer, &QTimer::timeout, [this] {
		m_frame = (m_frame + 1) % m_frameCount;
		if (m_onFrame)
			m_onFrame(m_frame);
	});
}

PLSLoadingAnimation::PLSLoadingAnimation(Style style, std::function<void(const QPixmap &)> onPixmap)
	: PLSLoadingAnimation(style, QSize(), std::move(onPixmap))
{
}

PLSLoadingAnimation::PLSLoadingAnimation(Style style, QSize pixmapSize, std::function<void(const QPixmap &)> onPixmap)
	: PLSLoadingAnimation([style, pixmapSize, onPixmap, frames = std::array<QPixmap, FrameCount>{}](int frame) mutable {
		  if (frame < 0 || frame >= FrameCount)
			  return;

		  QPixmap &pix = frames[frame];
		  if (pix.isNull()) {
			  QString path = loadingFramePath(style, frame);
			  pix = QPixmap(pls_get_app_data_path_pn(QStringLiteral("libprism/") + path));
			  if (!pix.isNull() && pixmapSize.isValid() && !pixmapSize.isEmpty())
				  pix = pix.scaled(pixmapSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
			  if (pix.isNull())
				  PLS_WARN(MODULE_NAME, "PLSLoadingAnimation: failed to load frame pixmap at %s", qUtf8Printable(path));
		  }

		  if (!pix.isNull() && onPixmap)
			  onPixmap(pix);
	  })
{
}

PLSLoadingAnimation::~PLSLoadingAnimation()
{
	m_timer.stop();
}

void PLSLoadingAnimation::start()
{
	m_frame = 0;
	if (m_onFrame)
		m_onFrame(0);
	m_timer.start(m_intervalMs);
}

void PLSLoadingAnimation::stop()
{
	m_timer.stop();
}
