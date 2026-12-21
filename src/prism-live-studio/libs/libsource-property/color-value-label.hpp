/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — ColorValueLabel
 *
 * Read-only colour value display. The colour fill and contrasting text are
 * painted directly so source-property CSS cannot replace the runtime colours.
 */

#pragma once

#include <QColor>
#include <QLabel>
#include <QPainter>
#include <QPaintEvent>
#include <QPalette>

class ColorValueLabel : public QLabel {
public:
	explicit ColorValueLabel(QWidget *parent = nullptr) : QLabel(parent)
	{
		setAlignment(Qt::AlignCenter);
		setAutoFillBackground(false);
	}

	void setColor(const QColor &color)
	{
		m_color = color;
		setText(color.alpha() == 255 ? color.name(QColor::HexRgb) : color.name(QColor::HexArgb));
		update();
	}

	QColor color() const { return m_color; }

protected:
	void paintEvent(QPaintEvent *) override
	{
		const QColor color = m_color.isValid() ? m_color : QColor(Qt::white);
		QPalette colorPalette;
		colorPalette.setColor(QPalette::Window, color);
		colorPalette.setColor(QPalette::WindowText, color.lightness() >= 160 ? Qt::black : Qt::white);
		const QColor background = colorPalette.color(QPalette::Window);
		const QColor foreground = colorPalette.color(QPalette::WindowText);

		QPainter painter(this);
		painter.setRenderHint(QPainter::Antialiasing);
		painter.setPen(Qt::NoPen);
		painter.setBrush(background);
		painter.drawRoundedRect(rect(), 3, 3);
		painter.setPen(foreground);
		painter.drawText(rect(), alignment(), text());
	}

private:
	QColor m_color;
};
