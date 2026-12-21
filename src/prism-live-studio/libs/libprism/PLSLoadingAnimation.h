/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once
#include <QPixmap>
#include <QSize>
#include <QString>
#include <QTimer>
#include <functional>

#include "libprism-globals.h"

// Generic 0..N-1 frame-cycling animation driver, plus a convenience overload that plays
// libprism's own bundled loading-N.svg / black-loading-N.svg frame set.
class LIBPRISM_API PLSLoadingAnimation {
public:
	enum class Style { White, Black };

	static constexpr int FrameCount = 8;
	static constexpr int IntervalMs = 100;

	// onFrame(frame): called with 0-based frame index (0..frameCount-1) on start() and on each tick.
	explicit PLSLoadingAnimation(std::function<void(int)> onFrame, int frameCount = FrameCount, int intervalMs = IntervalMs);

	// Convenience: cycles libprism's own bundled loading-N.svg / black-loading-N.svg (N = 1..8),
	// forwarding each loaded frame to onPixmap (skipping failed/null loads).
	PLSLoadingAnimation(Style style, std::function<void(const QPixmap &)> onPixmap);
	// Optionally scales each frame to pixmapSize once and reuses it on subsequent cycles.
	PLSLoadingAnimation(Style style, QSize pixmapSize, std::function<void(const QPixmap &)> onPixmap);

	~PLSLoadingAnimation();

	void start();
	void stop();

private:
	QTimer m_timer;
	int m_frame = 0;
	int m_frameCount;
	int m_intervalMs;
	std::function<void(int)> m_onFrame;
};
