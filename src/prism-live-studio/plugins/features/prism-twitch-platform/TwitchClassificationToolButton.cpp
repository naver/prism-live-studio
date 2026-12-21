/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "TwitchClassificationToolButton.h"

#include <QMouseEvent>
#include <QStyleOptionComboBox>
#include <QStylePainter>

void TwitchClassificationToolButton::setText(const QString &text)
{
	if (count() == 0)
		addItem(text);
	else
		setItemText(0, text);
	setCurrentIndex(0);
}

void TwitchClassificationToolButton::mousePressEvent(QMouseEvent *event)
{
	if (event->button() == Qt::LeftButton) {
		m_pressed = true;
		update();
		event->accept();
		return;
	}
	QComboBox::mousePressEvent(event);
}

void TwitchClassificationToolButton::mouseReleaseEvent(QMouseEvent *event)
{
	if (event->button() == Qt::LeftButton) {
		const bool clickedInside = m_pressed && rect().contains(event->position().toPoint());
		m_pressed = false;
		update();
		event->accept();
		if (clickedInside)
			emit clicked();
		return;
	}
	QComboBox::mouseReleaseEvent(event);
}

void TwitchClassificationToolButton::paintEvent(QPaintEvent *)
{
	QStylePainter painter(this);
	QStyleOptionComboBox option;
	initStyleOption(&option);
	if (m_pressed || property("expanded").toBool())
		option.state |= QStyle::State_Sunken | QStyle::State_On;

	// This is the same native paint path as QComboBox. It supplies the
	// QComboBox::drop-down geometry, separator, padding, and OBS arrow asset.
	painter.drawComplexControl(QStyle::CC_ComboBox, option);
	// QComboBox's own paint event draws the current label after the complex
	// control. Keep that step for this custom-painted subclass as well.
	painter.drawControl(QStyle::CE_ComboBoxLabel, option);
}
