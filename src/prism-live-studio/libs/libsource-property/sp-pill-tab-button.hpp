/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — SPPillTabButton
 *
 * Shared pill-shaped category/tab button used by source property dialogs
 * (Text Template, Background Template, ...). Flat and transparent when idle/hover,
 * filled #444444 when checked (#2d2d2d pressed), with a bold label coloured
 * #effc35 when checked and #ffffff otherwise. Fixed height 35 with a
 * content-hugging width (label + 32) so a tab row stays evenly spaced regardless
 * of label length; drive inter-tab gaps with the layout spacing.
 *
 * Header-only with no Q_OBJECT, matching HoverIconButton. Use
 * a QButtonGroup (exclusive) to drive checked state across a tab row.
 *
 * Display cap: the label is truncated internally to 100 characters and the whole
 * control is capped at 160px wide. When the label does not fit the current width it
 * is elided with "..." at the tail; hovering then shows the full original label via
 * tooltip, while the pill's hover fill stays the regular style. The minimum width
 * stays natural (label + padding) -- no extra minimum is imposed.
 */

#pragma once

#include <QColor>
#include <QFont>
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QResizeEvent>
#include <QString>

#include <libprism.h>

class SPPillTabButton : public QPushButton {
public:
	explicit SPPillTabButton(const QString &text, QWidget *parent = nullptr) : QPushButton(parent)
	{
		// Keep the full original label for the hover tooltip, but cap the drawn label at
		// kMaxLabelChars so an unbounded server-supplied group id cannot blow up the layout.
		m_fullText = text;
		m_label = text.left(kMaxLabelChars);

		setCheckable(true);
		setFlat(true);
		setFixedHeight(35);
		setCursor(Qt::PointingHandCursor);
		setMaximumWidth(kMaxControlWidth);
	}

	QSize sizeHint() const override
	{
		// The natural width is label + padding, measured with the same bold font used to draw it
		// (paintEvent), so the pill never thinks its own fully-shown label is overflowing. The
		// layout sizes the button from this hint, so it must already be capped at the 160px max:
		// a natural width over 160 (long label) means the pill is 160 with the label elided, a
		// natural width under 160 means it shows fully, matching the hover tooltip rule below.
		const int natural = boldMetrics().horizontalAdvance(m_label) + kPadding;
		return QSize(qMin(natural, kMaxControlWidth), height());
	}

protected:
	// The label is drawn bold (paintEvent), but QPushButton::fontMetrics() reports the widget's
	// non-bold font, which is narrower. Allocating and judging overflow with the plain width would
	// let a label that just fits be elided once drawn, so every width decision here uses the same
	// bold metrics the painter uses.
	QFontMetrics boldMetrics() const
	{
		QFont bold = font();
		bold.setBold(true);
		return QFontMetrics(bold);
	}

	void paintEvent(QPaintEvent *) override
	{
		QPainter painter(this);
		painter.setRenderHint(QPainter::Antialiasing);

		// A caller may make the widget taller than the 35px design pill to leave room for the
		// antialiased contour. Keep the painted capsule at 35px and center it vertically; the
		// default 35px widget retains its original half-pixel inset behavior.
		constexpr qreal kPillHeight = 35.0;
		constexpr qreal kRadius = 17.5;
		const qreal verticalInset = height() > kPillHeight ? (height() - kPillHeight) / 2.0 : 0.5;
		const qreal paintHeight = height() > kPillHeight ? kPillHeight : height() - 1.0;
		const QRectF paintRect(0.5, verticalInset, width() - 1.0, paintHeight);
		QPainterPath path;
		path.addRoundedRect(paintRect, kRadius, kRadius);

		QColor background = Qt::transparent;
		if (!isEnabled()) {
			background = isChecked() ? spThemeColor("--tab_bg_disabled", QColor(0x33, 0x33, 0x33)) : Qt::transparent;
		} else if (isDown()) {
			background = spThemeColor("--button_bg_down", QColor(0x2d, 0x2d, 0x2d));
		} else if (isChecked()) {
			background = spThemeColor("--button_bg", QColor(0x44, 0x44, 0x44));
		}
		painter.fillPath(path, background);

		QFont f = font();
		f.setBold(true);
		painter.setFont(f);
		const QColor textColor = !isEnabled() ? (isChecked() ? spThemeColor("--primary_lighter", QColor(0xef, 0xfc, 0x35))
													 : spThemeColor("--text_disabled", QColor(0x66, 0x66, 0x66)))
													 : (isChecked() ? spThemeColor("--primary_lighter", QColor(0xef, 0xfc, 0x35))
															 : spThemeColor("--text", QColor(Qt::white)));
		painter.setPen(textColor);
		// Draw the label, eliding with "..." only when it truly overflows the available (padded)
		// width. This deliberately does not lean on elidedText()'s boundary behaviour: when the
		// label's advance is exactly equal to the available width, elidedText() can still reserve
		// room for the ellipsis and clip the tail ("PRISM" -> "PRIS..."), so we compare first and
		// only fall back to elision when the label is strictly wider than the space.
		const int avail = width() - kPadding;
		const QString shown = (avail >= boldMetrics().horizontalAdvance(m_label)) ? m_label
												: QFontMetrics(f).elidedText(m_label, Qt::ElideRight, avail);
		painter.drawText(rect(), Qt::AlignCenter, shown);
	}

	void resizeEvent(QResizeEvent *event) override
	{
		QPushButton::resizeEvent(event);
		// Reveal the full label on hover whenever the drawn one is clipped; otherwise keep the
		// pill clean with no tooltip. Width (and the layout it comes from) is what decides this;
		// measured with the same bold metrics so a just-fitting label is not reported as clipped.
		const int avail = width() - kPadding;
		const bool clipped = avail < boldMetrics().horizontalAdvance(m_label);
		setToolTip(clipped ? m_fullText : QString());
	}

private:
	static QColor spThemeColor(const char *name, const QColor &fallback)
	{
		if (auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI)) {
			const QColor color = theme->color(QString::fromLatin1(name));
			if (color.isValid())
				return color;
		}
		return fallback;
	}

	// Horizontal padding on both sides of the label (32 total), matching the natural minimum width.
	static constexpr int kPadding = 32;
	// Whole-control max width; a wider label is elided instead of stretching the row unboundedly.
	static constexpr int kMaxControlWidth = 160;
	// Hard cap on the internally-kept label length.
	static constexpr int kMaxLabelChars = 100;

	QString m_fullText; // original, for the hover tooltip
	QString m_label;    // truncated to kMaxLabelChars, what gets drawn
};
