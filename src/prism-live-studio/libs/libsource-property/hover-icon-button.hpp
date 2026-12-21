/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — HoverIconButton
 *
 * A QPushButton that swaps its icon on mouse enter/leave/press. The icons come
 * from the plugin data dir (not a QRC), so the swap is done in code rather than
 * a QSS ":hover" image rule. Header-only, no Q_OBJECT (created in code, no .ui
 * promotion needed). Shared by TemplateCard (delete/rename badges) and the
 * custom-theme name dialog (close button).
 *
 * Two icon sets are supported: the plain normal/hover/pressed set from
 * setIcons(), and an optional "selected" set from setSelectedIcons() picked
 * while setSelected(true) is in effect (TemplateCard's rename pencil needs dark
 * artwork once the card's name row turns yellow). Callers that never set the
 * second set keep the plain three-state behavior.
 */

#pragma once

#include <QEnterEvent>
#include <QEvent>
#include <QHash>
#include <QIcon>
#include <QPushButton>
#include <QSize>
#include <QString>

class HoverIconButton : public QPushButton {
public:
	explicit HoverIconButton(QWidget *parent = nullptr) : QPushButton(parent) {}
	// pressedPath is optional (empty keeps the two-state behavior). QIcon-based
	// rendering keeps SVGs crisp at any devicePixelRatio, unlike QSS image:url.
	void setIcons(const QString &normalPath, const QString &hoverPath, const QSize &iconSz, const QString &pressedPath = QString())
	{
		unselectedPaths = {normalPath, hoverPath, pressedPath};
		setIconSize(iconSz);
		applyIcon();
	}
	// Optional second set, used while selected. pressedPath is optional here too.
	// Leaving this unset keeps the plain normal/hover/pressed behavior.
	void setSelectedIcons(const QString &normalPath, const QString &hoverPath, const QString &pressedPath = QString())
	{
		selectedPaths = {normalPath, hoverPath, pressedPath};
		applyIcon();
	}
	void setSelected(bool sel)
	{
		if (selectedState == sel)
			return;
		selectedState = sel;
		applyIcon();
	}

protected:
	// The icon is always applied BEFORE the base handler: QAbstractButton's
	// release handler emits clicked(), whose slot may delete this button (the
	// rename pencil rebuilds its card list), so nothing may touch it afterwards.
	void enterEvent(QEnterEvent *e) override
	{
		applyIconFor(isDown(), true);
		QPushButton::enterEvent(e);
	}
	void leaveEvent(QEvent *e) override
	{
		applyIconFor(isDown(), false);
		QPushButton::leaveEvent(e);
	}
	void mousePressEvent(QMouseEvent *e) override
	{
		applyIconFor(true, underMouse());
		QPushButton::mousePressEvent(e);
	}
	void mouseReleaseEvent(QMouseEvent *e) override
	{
		applyIconFor(false, underMouse());
		QPushButton::mouseReleaseEvent(e);
	}

private:
	struct IconPathSet {
		QString normal;
		QString hover;
		QString pressed;
	};

	void applyIcon() { applyIconFor(isDown(), underMouse()); }
	void applyIconFor(bool pressed, bool hovered)
	{
		const QString &path = resolvePath(pressed, hovered);
		if (!path.isEmpty())
			setIcon(iconFor(path));
	}
	// Picks which of the (up to) six state icons applies. An empty selected set
	// means the caller only wants the plain three states; an empty pressed path
	// keeps setIcons()'s documented two-state behavior (pressed reuses hover).
	const QString &resolvePath(bool pressed, bool hovered) const
	{
		const IconPathSet &set = (selectedState && !selectedPaths.normal.isEmpty()) ? selectedPaths : unselectedPaths;
		if (pressed && !set.pressed.isEmpty())
			return set.pressed;
		if ((pressed || hovered) && !set.hover.isEmpty())
			return set.hover;
		return set.normal;
	}
	// Keeps one QIcon per path alive so a hover swap reuses the already-rendered
	// SVG pixmaps instead of re-rasterizing them.
	const QIcon &iconFor(const QString &path)
	{
		auto it = iconCache.find(path);
		if (it == iconCache.end())
			it = iconCache.insert(path, QIcon(path));
		return it.value();
	}

	IconPathSet unselectedPaths;
	IconPathSet selectedPaths;
	QHash<QString, QIcon> iconCache;
	bool selectedState = false;
};
