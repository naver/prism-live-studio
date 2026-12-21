/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "color-select-row.hpp"
#include "ui_colorselectrow.h"

#include <QColorDialog>

#include "sp-colordialog.hpp"
#include "sp-locale.hpp"

namespace {

// The field is a pure display (not an editable text field); the colour is only
// ever changed via the picker button.
void makeReadoutField(QWidget *label)
{
	label->setAttribute(Qt::WA_TransparentForMouseEvents);
}

}

ColorSelectRow::ColorSelectRow(QWidget *parent) : QWidget(parent), ui(new Ui::ColorSelectRow)
{
	ui->setupUi(this);

	ui->colorSelectButton->setText(sp_tr("SourceProperty.SelectColor"));
	// Explicit vertical alignment, lib convention (see SliderSpin, and the Bar Settings grid in
	// av-properties-dialog.cpp): the themed field/button's QSS-reported height can still exceed the
	// shared CSS 40px height declared for both controls, so without this the row's HBoxLayout places both a few px lower than
	// their allotted cell — clipping their bottom edge and making the whole row (whose own height is
	// driven by this layout) read taller than the 40px rows elsewhere on the page. timer_details_page.ui,
	// which this row was extracted from, sets the same alignment on its equivalent items.
	ui->hLayout->setAlignment(ui->colorValue, Qt::AlignVCenter);
	ui->hLayout->setAlignment(ui->colorSelectButton, Qt::AlignVCenter);
	makeReadoutField(ui->colorValue);

	connect(ui->colorSelectButton, &QPushButton::clicked, this, [this]() {
		sp_detail::NativeColorDialogOwner dialogOwner(this);
		QColorDialog picker(m_color, dialogOwner.widget());
		picker.setObjectName(QStringLiteral("colorSelectRowDialog"));
		// The native QColorDialog carries an untranslated/empty title; set it explicitly so it
		// follows the current locale (same key as the "Select color" button label).
		picker.setWindowTitle(sp_tr("SourceProperty.SelectColor"));
		// The control round-trips RGBA (setColor / colorChanged carry alpha), so let the user edit
		// alpha too; otherwise re-picking any colour silently forces alpha back to 255 and destroys a
		// previously semi-transparent value.
		picker.setOption(QColorDialog::ShowAlphaChannel, true);
		if (picker.exec() != QDialog::Accepted)
			return;
		const QColor picked = picker.currentColor();
		if (picked.isValid()) {
			setColor(picked);
			emit colorChanged(m_color);
		}
	});

	setColor(Qt::white);
}

ColorSelectRow::~ColorSelectRow()
{
	delete ui;
}

void ColorSelectRow::setColor(const QColor &color)
{
	m_color = color;
	ui->colorValue->setColor(color);
}
