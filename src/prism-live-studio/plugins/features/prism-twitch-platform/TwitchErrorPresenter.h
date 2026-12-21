/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PRISM_TWITCH_ERROR_PRESENTER_H
#define PRISM_TWITCH_ERROR_PRESENTER_H

#include <QString>

class QWidget;

class TwitchErrorPresenter final {
public:
	static void show(QWidget *parent, const QString &prismCode, const QString &message);
};

#endif // PRISM_TWITCH_ERROR_PRESENTER_H
