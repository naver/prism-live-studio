/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — SPCheckBox
 *
 * QCheckBox compatibility wrapper. Styling is provided by the OBS theme; this
 * control does not load or define any custom CSS.
 */

#pragma once

#include "source-property-export.h"

#include <QCheckBox>

class LIBSOURCE_PROPERTY_API SPCheckBox : public QCheckBox {
	Q_OBJECT
public:
	explicit SPCheckBox(QWidget *parent = nullptr);
	explicit SPCheckBox(const QString &text, QWidget *parent = nullptr);
};
