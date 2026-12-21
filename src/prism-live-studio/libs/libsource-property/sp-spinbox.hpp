/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — SPSpinBox / SPDoubleSpinBox
 *
 * Themed QSpinBox / QDoubleSpinBox. Both apply the same data/css/spinbox.css
 * (copied verbatim from libprism Components.css, which groups QSpinBox and
 * QDoubleSpinBox) in their constructors. Arrow images are not duplicated; they
 * resolve through the "libprism:" search path libprism registers at app startup.
 */

#pragma once

#include "source-property-export.h"

#include <QDoubleSpinBox>
#include <QSpinBox>

class QWheelEvent;

class LIBSOURCE_PROPERTY_API SPSpinBox : public QSpinBox {
	Q_OBJECT
public:
	explicit SPSpinBox(QWidget *parent = nullptr);

protected:
	// Ignore the wheel unconditionally so scrolling the property page never changes
	// the value (event bubbles to the parent scroll area). Mirrors libprism PLSSpinBox.
	void wheelEvent(QWheelEvent *event) override;
};

class LIBSOURCE_PROPERTY_API SPDoubleSpinBox : public QDoubleSpinBox {
	Q_OBJECT
public:
	explicit SPDoubleSpinBox(QWidget *parent = nullptr);

protected:
	// Same wheel policy as SPSpinBox.
	void wheelEvent(QWheelEvent *event) override;
};
