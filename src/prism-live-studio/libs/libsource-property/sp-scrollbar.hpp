/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — SPScrollBar
 *
 * Themed QScrollBar. Applies data/css/scrollbar.css (copied verbatim from
 * libprism Components.css) in its constructor. No image resources are used.
 */

#pragma once

#include "source-property-export.h"

#include <QScrollBar>

class LIBSOURCE_PROPERTY_API SPScrollBar : public QScrollBar {
	Q_OBJECT
public:
	explicit SPScrollBar(QWidget *parent = nullptr);
	explicit SPScrollBar(Qt::Orientation orientation, QWidget *parent = nullptr);
};
