/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "pls-no-prism-source.hpp"

#include "ui_noPrismSource.h"

PLSNoPrismSource::PLSNoPrismSource(QWidget *parent) : QWidget(parent), ui(new Ui::PLSNoPrismSource)
{
	ui->setupUi(this);
}

PLSNoPrismSource::~PLSNoPrismSource()
{
	delete ui;
}

QLabel *PLSNoPrismSource::emptyStateLabel() const
{
	return ui->spEmptyStateLabel;
}

QPushButton *PLSNoPrismSource::addPrismSourceButton() const
{
	return ui->btnAddPrismSource;
}
