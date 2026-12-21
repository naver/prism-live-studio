/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — SPSlider
 *
 * Compatibility QSlider type used by existing libsource-property/plugin UIs.
 * Its appearance intentionally comes from OBS's global QSlider stylesheet.
 */

#pragma once

#include "source-property-export.h"

#include <QSlider>

class LIBSOURCE_PROPERTY_API SPSlider : public QSlider {
	Q_OBJECT
public:
	explicit SPSlider(QWidget *parent = nullptr);
	explicit SPSlider(Qt::Orientation orientation, QWidget *parent = nullptr);

private:
	void initStyle();
};
