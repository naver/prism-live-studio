/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QObject>

class AppEvent : public QObject {
public:
	using QObject::QObject;

	bool eventFilter(QObject *watched, QEvent *event) override;
};
