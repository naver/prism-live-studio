/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "sp-combobox.hpp"

#include "sp-scroll-wheel.hpp"

#include <QWheelEvent>

SPComboBox::SPComboBox(QWidget *parent) : QComboBox(parent)
{
	setMaxVisibleItems(5);
}

void SPComboBox::wheelEvent(QWheelEvent *event)
{
	if (sp_detail::forwardWheelToScrollArea(this, event))
		return;
	event->ignore();
}

void SPComboBox::showPopup()
{
	// Emit first so a listener can (re)fill the items the popup is about to lay out.
	emit aboutToShowPopup();
	QComboBox::showPopup();
}

void SPComboBox::hidePopup()
{
	// Emit last, once the popup is actually down: a listener may repopulate the items,
	// which is not safe while the view is still visible. Qt also calls hidePopup() when
	// no popup is showing, so listeners must treat this as idempotent.
	QComboBox::hidePopup();
	emit popupClosed();
}
