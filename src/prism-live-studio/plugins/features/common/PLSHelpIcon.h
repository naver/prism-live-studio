/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QObject>
#include <QLabel>

class PLSHelpIcon : public QLabel {
	Q_OBJECT

public:
	PLSHelpIcon(QWidget *parent = nullptr, bool handleTooltip = true);
	void setHandleTooltip(bool handleTooltip);

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	bool handleTooltip;
};