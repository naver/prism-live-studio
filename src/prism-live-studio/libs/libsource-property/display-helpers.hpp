// Trimmed from obs-studio/frontend/utility/display-helpers.hpp — only the
// helpers the embedded preview needs (scale/center + pixel size).
#pragma once

#include <algorithm>

#include <QSize>
#include <QWidget>

static inline void GetScaleAndCenterPos(int baseCX, int baseCY, int windowCX, int windowCY, int &x, int &y,
					float &scale)
{
	double windowAspect, baseAspect;
	int newCX, newCY;

	windowAspect = double(windowCX) / double(windowCY);
	baseAspect = double(baseCX) / double(baseCY);

	if (windowAspect > baseAspect) {
		scale = float(windowCY) / float(baseCY);
		newCX = int(double(windowCY) * baseAspect);
		newCY = windowCY;
	} else {
		scale = float(windowCX) / float(baseCX);
		newCX = windowCX;
		newCY = int(float(windowCX) / baseAspect);
	}

	x = windowCX / 2 - newCX / 2;
	y = windowCY / 2 - newCY / 2;
}

// Scaled source pixel size, floored at 1px: int(scale * base) truncates toward
// zero, so a tiny preview scale cap must never collapse the viewport to empty.
static inline QSize GetScaledSourcePixelSize(int baseCX, int baseCY, float scale)
{
	return QSize(std::max(1, int(scale * float(baseCX))), std::max(1, int(scale * float(baseCY))));
}

static inline void GetScaleAndCenterPosWithLimit(int baseCX, int baseCY, int windowCX, int windowCY, int &x, int &y,
						 float &scale, float maxScale)
{
	GetScaleAndCenterPos(baseCX, baseCY, windowCX, windowCY, x, y, scale);
	if (maxScale > 0.0f && scale > maxScale) {
		scale = maxScale;
		const QSize pixelSize = GetScaledSourcePixelSize(baseCX, baseCY, scale);
		x = windowCX / 2 - pixelSize.width() / 2;
		y = windowCY / 2 - pixelSize.height() / 2;
	}
}

static inline QSize GetPixelSize(QWidget *widget)
{
	return widget->size() * widget->devicePixelRatioF();
}
