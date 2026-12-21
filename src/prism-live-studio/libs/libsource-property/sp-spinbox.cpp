/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "sp-spinbox.hpp"

#include <QWheelEvent>

SPSpinBox::SPSpinBox(QWidget *parent) : QSpinBox(parent) {}

void SPSpinBox::wheelEvent(QWheelEvent *event)
{
	event->ignore();
}

SPDoubleSpinBox::SPDoubleSpinBox(QWidget *parent) : QDoubleSpinBox(parent) {}

void SPDoubleSpinBox::wheelEvent(QWheelEvent *event)
{
	event->ignore();
}
