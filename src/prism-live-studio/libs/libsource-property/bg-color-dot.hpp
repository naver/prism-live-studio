/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — BgColorDot
 *
 * A "default colour" swatch: a checkable circular colour dot, a
 * faithful port of the original BORDER_PAINT_BUTTON (BorderImageButton). The dot
 * is painted (drawEllipse) in the item colour; a two-colour entry paints a linear
 * gradient (the "line" border style); the selected dot gets a 2px yellow ring;
 * a disabled dot is dimmed by a translucent overlay (the original's #4d2e2e2e).
 * An unchecked dot can optionally get a thin white outline (matching the original swatch stroke) —
 * off by default so existing consumers (e.g. text-template's palette) are unchanged; enable it per
 * instance via setUncheckedOutlineEnabled(true).
 * Header-only, no Q_OBJECT (created in code, same style as HoverIconButton).
 */

#pragma once

#include <QColor>
#include <QLinearGradient>
#include <QPaintEvent>
#include <QPainter>
#include <QPen>
#include <QStringList>
#include <QToolButton>

#include <libprism.h>

namespace {
inline QColor bgColorDotThemeColor(const char *name, const QColor &fallback)
{
	auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
	const QColor color = theme ? theme->color(QString::fromLatin1(name)) : QColor();
	return color.isValid() ? color : fallback;
}
} // namespace

// QToolButton, NOT QPushButton: host themes style QPushButton heavily
// (height/margins), which clipped the painted circle; QToolButton dodges that
// entire rule block (same base the original BorderImageButton used).
class BgColorDot : public QToolButton {
public:
	explicit BgColorDot(QWidget *parent = nullptr) : QToolButton(parent)
	{
		setCheckable(true);
		setCursor(Qt::PointingHandCursor);
		setObjectName(QStringLiteral("bgColorDot"));
		setDotSize(36); // intrinsic dot size
	}

	void setDotSize(int px)
	{
		setFixedSize(px, px);
	}

	// One "#rrggbb" -> solid dot; two -> gradient (the "line" style). This is the
	// template's defaultColors[i] entry (already split on '/').
	void setColors(const QStringList &colors)
	{
		m_colors = colors;
		update();
	}

	// Opt-in: draw a thin white outline while unchecked. Off by default so this shared control does
	// not alter existing consumers; the audio-visualizer solid-colour palette enables it.
	void setUncheckedOutlineEnabled(bool enabled)
	{
		if (m_uncheckedOutline == enabled)
			return;
		m_uncheckedOutline = enabled;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		// Centre the circle in the full widget rect (NOT contentsRect(): a
		// QPushButton's contentsRect is inset by the style's frame, which offset
		// the ellipse and clipped its bottom in the fixed-size dot).
		const int d = qMin(width(), height()) - 2; // 1px margin each side
		const QRect r((width() - d) / 2, (height() - d) / 2, d, d);
		QPainter painter(this);
		painter.setRenderHints(QPainter::Antialiasing);
		painter.setPen(Qt::NoPen);

		if (m_colors.size() >= 2) {
			QLinearGradient g(r.topLeft(), r.bottomRight());
			g.setColorAt(0, QColor(m_colors.at(0)));
			g.setColorAt(1, QColor(m_colors.at(1)));
			painter.setBrush(g);
		} else {
			QColor c = m_colors.isEmpty() ? QColor() : QColor(m_colors.at(0));
			if (!c.isValid())
				c = QColor(QStringLiteral("#2e2e2e"));
			painter.setBrush(c);
		}
		painter.drawEllipse(r);

		if (!isEnabled()) {
			// Translucent dim overlay — the original BorderImageButton #4d2e2e2e.
			painter.setBrush(QColor(0x2e, 0x2e, 0x2e, 0x4d));
			painter.drawEllipse(r);
		}
		if (isChecked()) {
			painter.setBrush(Qt::NoBrush);
			QPen pen(bgColorDotThemeColor("--primary_lighter", QColor(0xef, 0xfc, 0x35)));
			pen.setWidth(2);
			painter.setPen(pen);
			painter.drawEllipse(r.adjusted(1, 1, -1, -1));
		} else if (m_uncheckedOutline) {
			// Thin white outline while unchecked (matches the original swatch stroke). Opt-in only.
			painter.setBrush(Qt::NoBrush);
			QPen pen(QColor(QStringLiteral("#ffffff")));
			pen.setWidth(1);
			painter.setPen(pen);
			painter.drawEllipse(r);
		}
	}

private:
	QStringList m_colors;
	bool m_uncheckedOutline = false;
};
