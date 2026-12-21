/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — SliderSpin
 *
 * Reusable "[label] + QSlider + QSpinBox" composite (e.g. Font Size, Opacity,
 * Window Transparency). The slider stretches to fill; the spin-box is a fixed
 * width. Inner controls are exposed via slider()/spinBox() so callers can wire
 * them (value sync, settings). Disabled styling mirrors the original. Structure
 * lives in ui/sliderspin.ui; styling in data/css/sliderspin.css.
 */

#pragma once

#include "source-property-export.h"

#include <QString>
#include <QWidget>

class SPSlider;
class SPSpinBox;

namespace Ui {
class SliderSpin;
}

class LIBSOURCE_PROPERTY_API SliderSpin : public QWidget {
	Q_OBJECT
public:
	SliderSpin(int min, int max, bool percentSuffix, const QString &leadLabel = QString(), QWidget *parent = nullptr);
	~SliderSpin() override;

	SPSlider *slider() const;
	SPSpinBox *spinBox() const;

private:
	Ui::SliderSpin *ui = nullptr;
};
