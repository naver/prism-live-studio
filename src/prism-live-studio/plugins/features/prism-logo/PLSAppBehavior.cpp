/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSAppBehavior.h"
#include "PLSBlockDump.h"

#include <qabstractitemview.h>
#include <qabstractspinbox.h>
#include <qaction.h>
#include <qcheckbox.h>
#include <qcombobox.h>
#include <qevent.h>
#include <qlineedit.h>
#include <qmenu.h>
#include <qplaintextedit.h>
#include <qpushbutton.h>
#include <qradiobutton.h>
#include <qslider.h>
#include <qspinbox.h>
#include <qtabbar.h>
#include <qtextedit.h>
#include <qtoolbutton.h>
#include <qwidget.h>

namespace {

// Stores the pre-hover cursor on the widget so Leave/restore can put it back, instead of
// unconditionally clearing whatever cursor the widget itself set (e.g. a disabled button
// explicitly using Qt::ArrowCursor). Storing the full QCursor (not just its shape) preserves
// custom bitmap cursors; storing whether WA_SetCursor was set preserves "no cursor of its own,
// follows the parent's" widgets instead of pinning them to an explicit cursor on restore.
constexpr const char *kHadExplicitCursorProperty = "plsHadExplicitCursor";
constexpr const char *kOriginalCursorProperty = "plsOriginalCursor";

// Marks a viewport whose Qt::WA_Hover this filter turned on for the duration of one hover, so it
// can be turned back off on Leave. WA_Hover (delivering QEvent::HoverMove) is used instead of
// Qt::WA_MouseTracking (QEvent::MouseMove) deliberately: QAbstractItemView's HoverMove handling
// only repaints a hover highlight (QAbstractItemViewPrivate::setHoverIndex()), while its
// mouseMoveEvent() (driven by mouse tracking) also runs QAbstractItemViewPrivate::checkMouseMove()
// and emits entered(QModelIndex) — which QComboBox's popup wires to setCurrentIndex(). Forcing
// mouse tracking on would let a plain, button-less hover change the combo's current selection;
// hover events carry no such side effect, so they're the correct mechanism for a cursor-only fix.
constexpr const char *kHoverEnabledByFilterProperty = "plsHoverEnabledByFilter";

// Turns on Qt::WA_Hover for `widget` if this filter hasn't already, so QEvent::HoverMove starts
// arriving. Applies equally to QMenu (decoupling per-action cursor updates from the active
// style's SH_Menu_MouseTracking hint, which some styles report false for) and item-view viewports.
void enableHoverTracking(QWidget *widget)
{
	if (!widget->testAttribute(Qt::WA_Hover)) {
		widget->setAttribute(Qt::WA_Hover, true);
		widget->setProperty(kHoverEnabledByFilterProperty, true);
	}
}

// Turns Qt::WA_Hover back off, but only if this filter was the one that turned it on — never
// clobbers a hover attribute some other part of the app relies on.
void disableHoverTrackingIfEnabledByFilter(QWidget *widget)
{
	if (widget->property(kHoverEnabledByFilterProperty).toBool()) {
		widget->setAttribute(Qt::WA_Hover, false);
		widget->setProperty(kHoverEnabledByFilterProperty, QVariant());
	}
}

void applyPointingHandCursor(QWidget *widget)
{
	if (widget->cursor().shape() == Qt::PointingHandCursor)
		return;
	widget->setProperty(kHadExplicitCursorProperty, widget->testAttribute(Qt::WA_SetCursor));
	widget->setProperty(kOriginalCursorProperty, QVariant::fromValue(widget->cursor()));
	widget->setCursor(Qt::PointingHandCursor);
}

void restoreOriginalCursor(QWidget *widget)
{
	// No stored flag means applyPointingHandCursor() was never called for the current hover
	// (e.g. the pointer landed straight on a disabled action/item) — leave the widget's own
	// cursor alone instead of touching it.
	const auto hadExplicitCursor = widget->property(kHadExplicitCursorProperty);
	if (!hadExplicitCursor.isValid())
		return;
	if (hadExplicitCursor.toBool()) {
		const auto originalCursor = widget->property(kOriginalCursorProperty);
		if (originalCursor.canConvert<QCursor>())
			widget->setCursor(originalCursor.value<QCursor>());
	} else {
		widget->unsetCursor();
	}
	widget->setProperty(kHadExplicitCursorProperty, QVariant());
	widget->setProperty(kOriginalCursorProperty, QVariant());
}

// Widget classes that get a plain whole-widget pointing-hand cursor (no per-action/per-item
// granularity). Extend this list, not the call site, when another such control needs the cursor.
bool isPlainHoverWidget(const QMetaObject *mo)
{
	static const QMetaObject *const kTypes[] = {
		&QPushButton::staticMetaObject,  &QToolButton::staticMetaObject, &QComboBox::staticMetaObject, &QCheckBox::staticMetaObject,
		&QRadioButton::staticMetaObject, &QSlider::staticMetaObject,     &QSpinBox::staticMetaObject,  &QTabBar::staticMetaObject,
	};
	for (auto *type : kTypes) {
		if (mo->inherits(type))
			return true;
	}
	return false;
}

bool isMenuActionClickable(QMenu *menu, const QPoint &pos)
{
	auto action = menu->actionAt(pos);
	return menu->isEnabled() && action && action->isEnabled() && !action->isSeparator();
}

// Shared by the MouseMove and HoverMove paths below (QMenu is driven by both).
void updateMenuCursor(QMenu *menu, const QPoint &pos)
{
	if (isMenuActionClickable(menu, pos))
		applyPointingHandCursor(menu);
	else
		restoreOriginalCursor(menu);
}

// Any QAbstractItemView (QListWidget, plain QListView-based lists, QComboBox's internal
// QComboBoxListView popup, ...) delivers mouse events over rows with no index widget covering
// them to its viewport() child, not to the view instance itself, and indexAt()/model() flags
// expect viewport-local coordinates.
bool isModelIndexClickable(QAbstractItemView *view, const QPoint &pos)
{
	if (!view->isEnabled())
		return false;
	const auto index = view->indexAt(pos);
	return index.isValid() && (index.flags() & Qt::ItemIsEnabled);
}

// Returns the owning QAbstractItemView when `widget` is that view's viewport, else nullptr.
QAbstractItemView *itemViewForViewport(QWidget *widget)
{
	auto view = qobject_cast<QAbstractItemView *>(widget->parentWidget());
	if (view && widget == view->viewport())
		return view;
	return nullptr;
}

// Standard Qt editing widgets keep their own meaningful cursor (e.g. the text-edit I-beam) and
// must never be overridden with a pointing hand, whether they're a QAbstractItemDelegate cell
// editor or used standalone anywhere else in the app.
bool hasOwnCursorSemantics(const QMetaObject *mo)
{
	static const QMetaObject *const kTypes[] = {
		&QLineEdit::staticMetaObject,
		&QAbstractSpinBox::staticMetaObject,
		&QTextEdit::staticMetaObject,
		&QPlainTextEdit::staticMetaObject,
	};
	for (auto *type : kTypes) {
		if (mo->inherits(type))
			return true;
	}
	return false;
}

// QAbstractItemView::setIndexWidget() reparents the widget to be a direct child of viewport()
// (see QAbstractItemView::setIndexWidget()); such per-row widgets (e.g. OBS's SourceTreeItem in
// the Sources list) receive real Enter/Leave/mouse events themselves like any other widget, so
// they need no per-item enabled tracking of their own here — none of this app's item views clear
// Qt::ItemIsEnabled on their rows, so a plain whole-widget hover cursor (like isPlainHoverWidget)
// is enough; the existing `widget->isEnabled()` Enter-time check still protects against a row
// widget that genuinely is disabled.
//
// NOTE: QAbstractItemView::indexWidget() cannot be used to exclude transient delegate cell
// editors (e.g. a QLineEdit created while editing an editable cell) — confirmed via Qt 6.7.0
// source that indexWidget() resolves through the SAME internal storage
// (QAbstractItemViewPrivate::editorForIndex()) that transient editors use, so it returns an
// active editor too, not just persistent setIndexWidget() widgets. hasOwnCursorSemantics()
// above is what actually distinguishes them.
bool isItemViewIndexWidget(QWidget *widget)
{
	if (hasOwnCursorSemantics(widget->metaObject()))
		return false;
	auto viewport = widget->parentWidget();
	if (!viewport || viewport == widget)
		return false;
	auto view = qobject_cast<QAbstractItemView *>(viewport->parentWidget());
	return view && viewport == view->viewport();
}

// Re-evaluates and applies/restores the cursor for `widget` at its current pointer position,
// without waiting for a fresh Enter/Leave/MouseMove/HoverMove. Needed in two cases: (1) a widget
// re-enabled while the pointer is still over it gets no fresh event to prompt a recheck; (2) a
// fine-grained widget (menu/item-view) that appears directly under an already-stationary pointer
// (e.g. a context menu opened without the mouse moving afterward) may see no HoverMove/MouseMove
// at all, leaving the cursor at whatever it was before Enter until the pointer actually moves.
void refreshCursorAtCurrentPosition(QWidget *widget, bool isMenu, QAbstractItemView *viewportItemView, bool isFineGrainedWidget)
{
	if (isMenu) {
		enableHoverTracking(widget);
		auto menu = static_cast<QMenu *>(widget);
		const auto pos = widget->mapFromGlobal(QCursor::pos());
		if (isMenuActionClickable(menu, pos))
			applyPointingHandCursor(menu);
	} else if (viewportItemView) {
		enableHoverTracking(widget);
		const auto pos = widget->mapFromGlobal(QCursor::pos());
		if (isModelIndexClickable(viewportItemView, pos))
			applyPointingHandCursor(widget);
	} else if (!isFineGrainedWidget && (isPlainHoverWidget(widget->metaObject()) || isItemViewIndexWidget(widget))) {
		applyPointingHandCursor(widget);
	}
}

} // namespace

bool AppEvent::eventFilter(QObject *watched, QEvent *event)
{
	PLSBlockDump::Instance()->UpdateNotifyEvent(watched, event);

	const auto eventType = event->type();
	// Only these event types carry cursor-relevant state below; add a `case` here, not another
	// `&&`, when a future event type needs handling.
	switch (eventType) {
	case QEvent::Enter:
	case QEvent::Leave:
	case QEvent::MouseMove:
	case QEvent::HoverMove:
	case QEvent::EnabledChange:
		break;
	default:
		return false;
	}
	if (!watched->isWidgetType())
		return false;

	auto widget = static_cast<QWidget *>(watched);
	const auto mo = watched->metaObject();
	const bool isMenu = mo->inherits(&QMenu::staticMetaObject);
	// A widget can't be both a QMenu and an item-view viewport; skip the qobject_cast lookup
	// (pointless for every button/combo/etc. that reaches this filter) once isMenu is known.
	auto viewportItemView = isMenu ? nullptr : itemViewForViewport(widget);

	// QMenu/item-view viewports need per-row/per-action granularity (handled below via
	// MouseMove/HoverMove); applying the pointing hand on Enter for the whole widget would
	// reintroduce the bug for the brief window before the first move event arrives.
	const bool isFineGrainedWidget = isMenu || viewportItemView || mo->inherits(&QAbstractItemView::staticMetaObject);

	// A widget disabled while the pointer is still hovering it gets no further Enter/Leave (and
	// stops receiving MouseMove/HoverMove); without this, a pointing-hand cursor applied before
	// the disable would linger until the pointer actually leaves. React immediately instead.
	// Conversely, re-enabling while still hovered gets no fresh Enter/HoverMove either, so the
	// cursor would otherwise stay wrong until the pointer leaves and re-enters — recompute it
	// immediately from the current pointer position instead.
	if (eventType == QEvent::EnabledChange) {
		if (!widget->isEnabled()) {
			disableHoverTrackingIfEnabledByFilter(widget);
			restoreOriginalCursor(widget);
		} else if (widget->underMouse()) {
			refreshCursorAtCurrentPosition(widget, isMenu, viewportItemView, isFineGrainedWidget);
		}
		return false;
	}

	if (eventType == QEvent::Enter || eventType == QEvent::Leave) {
		// isFineGrainedWidget short-circuits the isPlainHoverWidget() scan for QMenu/item views.
		const bool matched = isFineGrainedWidget || isPlainHoverWidget(mo) || isItemViewIndexWidget(widget);
		if (matched) {
			if (eventType == QEvent::Enter) {
				if (isFineGrainedWidget) {
					// refreshCursorAtCurrentPosition() enables Qt::WA_Hover (needed for
					// QEvent::HoverMove to be delivered at all, for both QMenu — decoupling from
					// the active style's SH_Menu_MouseTracking hint — and item-view viewports)
					// and immediately applies the correct cursor for the current pointer
					// position. Enter alone doesn't guarantee a HoverMove/MouseMove follows (a
					// popup can appear directly under an already-stationary pointer), so waiting
					// for one would leave a stale cursor until the pointer actually moves.
					refreshCursorAtCurrentPosition(widget, isMenu, viewportItemView, isFineGrainedWidget);
				} else if (widget->isEnabled()) {
					applyPointingHandCursor(widget);
				}
			} else {
				disableHoverTrackingIfEnabledByFilter(widget);
				restoreOriginalCursor(widget);
			}
		}
		return false;
	}

	// QMenu resolves per-action clickability from real QEvent::MouseMove too (QMenu enables its
	// own mouse tracking conditionally via the SH_Menu_MouseTracking style hint) in addition to
	// QEvent::HoverMove below, so it still updates promptly even before Qt::WA_Hover takes effect.
	if (eventType == QEvent::MouseMove) {
		if (!isMenu)
			return false;
		updateMenuCursor(static_cast<QMenu *>(widget), static_cast<QMouseEvent *>(event)->position().toPoint());
		return false;
	}

	// eventType == QEvent::HoverMove — the primary mechanism for both QMenu (independent of the
	// active style's mouse-tracking hint) and item-view viewports (avoiding
	// QAbstractItemView::entered()'s side effects; see kHoverEnabledByFilterProperty above).
	if (isMenu) {
		updateMenuCursor(static_cast<QMenu *>(widget), static_cast<QHoverEvent *>(event)->position().toPoint());
	} else if (viewportItemView) {
		// Cursor is applied to `widget` (the viewport), the widget actually under the pointer;
		// setting it on the view frame would have no visible effect over the row area.
		const auto pos = static_cast<QHoverEvent *>(event)->position().toPoint();
		if (isModelIndexClickable(viewportItemView, pos))
			applyPointingHandCursor(widget);
		else
			restoreOriginalCursor(widget);
	}

	return false;
}
