/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSHelpIcon.h"

PLSHelpIcon::PLSHelpIcon(QWidget *parent, bool handleTooltip_) : QLabel(parent), handleTooltip(handleTooltip_)
{
	setFrameShape(QFrame::NoFrame);
	setProperty("showHandCursor", QVariant(true));
#if defined(Q_OS_MACOS)
	installEventFilter(this);
#endif
}

void PLSHelpIcon::setHandleTooltip(bool handleTooltip)
{
	this->handleTooltip = handleTooltip;
}

bool PLSHelpIcon::eventFilter(QObject *watched, QEvent *event)
{
#if defined(Q_OS_MACOS)
	if (!handleTooltip) {
		return QLabel::eventFilter(watched, event);
	}
	if (watched == this && event->type() == QEvent::ToolTip) {
		QPoint pos = this->rect().center();
		QPoint global = this->mapToGlobal(pos);
		QToolTip::showText(QPoint(global.rx(), global.ry() - 20), this->toolTip(), this);
		return true;
	}
#endif
	return QLabel::eventFilter(watched, event);
}