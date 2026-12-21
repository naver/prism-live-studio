/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — SPComboBox
 *
 * Source-property QComboBox with source-list popup and wheel-event behavior.
 */

#pragma once

#include "source-property-export.h"

#include <QComboBox>

class QWheelEvent;

class LIBSOURCE_PROPERTY_API SPComboBox : public QComboBox {
	Q_OBJECT
public:
	explicit SPComboBox(QWidget *parent = nullptr);

signals:
	// Emitted before the popup opens, so an owner can fill the list on demand instead of
	// keeping it in sync while it is not even on screen.
	void aboutToShowPopup();
	// Emitted after the popup closes, including when it closes without a pick. An owner
	// whose closed-state text is not one of the listed items has to restore it here.
	void popupClosed();

protected:
	// Forward wheel scrolling to the enclosing scroll area instead of consuming it to
	// change the selection, so hovering an unfocused combo never blocks the property
	// page from scrolling (matches the timer source / 5.1.3 behaviour).
	void wheelEvent(QWheelEvent *event) override;

	void showPopup() override;
	void hidePopup() override;
};
