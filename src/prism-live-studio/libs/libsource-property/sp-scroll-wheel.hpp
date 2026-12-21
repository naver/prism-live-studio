/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — wheel-forward helper.
 *
 * Forward a control's wheel event to the enclosing scroll area so hovering an
 * unfocused combo/spin never consumes the wheel and blocks the property page from
 * scrolling (matches 5.1.3 / the timer source behaviour). Header-only so it can be
 * used from widget classes and unit-tested without linking the library.
 */
#pragma once

#include <QAbstractScrollArea>
#include <QApplication>
#include <QWheelEvent>
#include <QWidget>

namespace sp_detail {

// Send `event` to the nearest ancestor scroll area's viewport so the page scrolls.
// Returns false when there is no scroll-area ancestor (caller should then ignore()).
inline bool forwardWheelToScrollArea(QWidget *widget, QWheelEvent *event)
{
	for (QWidget *ancestor = widget->parentWidget(); ancestor; ancestor = ancestor->parentWidget()) {
		if (auto *scrollArea = qobject_cast<QAbstractScrollArea *>(ancestor)) {
			QApplication::sendEvent(scrollArea->viewport(), event);
			return true;
		}
	}
	return false;
}

} // namespace sp_detail
