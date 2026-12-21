/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSYoutubeDateTime.h"

#include <QDateTime>
#include <QLocale>

QString PLSYoutubeDateTime::timeStampToString(long timeStamp)
{
	if (timeStamp <= 0)
		return {};

	const auto utcTime = timeStamp - QDateTime::currentDateTime().offsetFromUtc();
	QDateTime dateTime = QDateTime::fromSecsSinceEpoch(utcTime);
	dateTime.setTimeSpec(Qt::UTC);
	const QLocale locale(QLocale::English);
	return locale.toString(dateTime, QStringLiteral("yyyy-MM-dd'T'HH:mm:ss'Z'"));
}
