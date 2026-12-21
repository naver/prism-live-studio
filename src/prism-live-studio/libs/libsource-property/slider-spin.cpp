/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "slider-spin.hpp"
#include "sp-slider.hpp"
#include "sp-spinbox.hpp"
#include "ui_sliderspin.h"

SliderSpin::SliderSpin(int min, int max, bool percentSuffix, const QString &leadLabel, QWidget *parent) : QWidget(parent), ui(new Ui::SliderSpin)
{
	ui->setupUi(this);

	// Optional lead label: hidden (removed from the layout, no gap) when unset.
	if (leadLabel.isEmpty())
		ui->sliderLabel->hide();
	else
		ui->sliderLabel->setText(leadLabel);

	ui->slider->setRange(min, max);
	ui->spinBox->setRange(min, max);
	if (percentSuffix)
		ui->spinBox->setSuffix(QStringLiteral("%"));
	// Width AND height fixed in code, not via QSS: the OBS theme's QSpinBox
	// padding + up/down sub-controls are not counted in a QSS min/max-width or
	// -height, so a QSS size renders larger than requested (e.g. 86 -> ~106).
	// setFixedSize forces the real widget geometry. Border/margin come from css.
	ui->spinBox->setFixedSize(86, 40); // intrinsic spin-box size
	// Vertically centre the (short) slider against the (taller) spin-box so their
	// centre lines match and the spin-box is not clipped.
	ui->hLayout->setAlignment(ui->slider, Qt::AlignVCenter);
	ui->hLayout->setAlignment(ui->spinBox, Qt::AlignVCenter);
}

SliderSpin::~SliderSpin()
{
	delete ui;
}

SPSlider *SliderSpin::slider() const
{
	return ui->slider;
}

SPSpinBox *SliderSpin::spinBox() const
{
	return ui->spinBox;
}
