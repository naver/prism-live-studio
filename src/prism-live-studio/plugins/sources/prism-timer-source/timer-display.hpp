/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include "timer-runtime.hpp"

#include <QColor>
#include <QFont>
#include <QImage>

struct TimerDisplay {
	TimerTemplate style = TimerTemplate::Basic;
	QFont font;
	QColor foreground = Qt::white;
	QColor background = Qt::transparent;
	qreal opacity = 1.0;
	QString caption;
	QString endCaption;

	QSize size(TimerMode mode) const;
	QImage paint(TimerMode mode, TimerState state, std::int64_t seconds) const;
};
