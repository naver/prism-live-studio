/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — ColorSelectRow
 *
 * Reusable "colour hex field + [Select color] button" row, extracted from
 * prism-timer-source's text/background colour rows (timer_details_page.ui): a
 * read-only, centred QLabel showing the picked colour's hex value
 * (matching the timer rows' effective render — see colorselectrow.css) next to a
 * themed QPushButton that opens a native QColorDialog. On pick it updates
 * the field and emits colorChanged(); the caller persists the value. Structure in
 * ui/colorselectrow.ui; styling in data/css/colorselectrow.css; button text from
 * the library locale (SourceProperty.SelectColor).
 */

#pragma once

#include "source-property-export.h"

#include <QColor>
#include <QWidget>

namespace Ui {
class ColorSelectRow;
}

class LIBSOURCE_PROPERTY_API ColorSelectRow : public QWidget {
	Q_OBJECT
public:
	explicit ColorSelectRow(QWidget *parent = nullptr);
	~ColorSelectRow() override;

	void setColor(const QColor &color);
	QColor color() const { return m_color; }

signals:
	void colorChanged(const QColor &color);

private:
	Ui::ColorSelectRow *ui = nullptr;
	QColor m_color;
};
