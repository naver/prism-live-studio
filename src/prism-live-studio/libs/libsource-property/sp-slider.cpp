/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "sp-slider.hpp"

#ifdef _WIN32
#include <QApplication>
#include <QProxyStyle>

namespace {
class SPSliderStyle : public QProxyStyle {
public:
	SPSliderStyle() : QProxyStyle(QStringLiteral("windowsvista")) {}

	int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget, QStyleHintReturn *returnData) const override
	{
		const int value = QApplication::style()->styleHint(hint, option, widget, returnData);
		if (hint == SH_Slider_AbsoluteSetButtons)
			return value | Qt::LeftButton;
		if (hint == SH_Slider_PageSetButtons)
			return value & ~Qt::LeftButton;
		return value;
	}
};
}
#endif

SPSlider::SPSlider(QWidget *parent) : QSlider(parent)
{
	initStyle();
}

SPSlider::SPSlider(Qt::Orientation orientation, QWidget *parent) : QSlider(orientation, parent)
{
	initStyle();
}

void SPSlider::initStyle()
{
#ifdef _WIN32
	// Keep OBS's Windows base style without taking ownership of the application style.
	auto *sliderStyle = new SPSliderStyle;
	sliderStyle->setParent(this);
	setStyle(sliderStyle);
#endif
}
