/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSDateTime.h"

#include <QDateTime>
#include <QLocale>
#include <QRegularExpression>
#include <QTimeZone>

QString PLSDateTime::timeStampToUTCString(qint64 timeStamp)
{
	if (timeStamp <= 0)
		return {};

	QDateTime dateTime = QDateTime::fromSecsSinceEpoch(timeStamp);
	const int timeOffset = dateTime.offsetFromUtc() / 3600;
	const QString timeZoneString = QStringLiteral(" UTC%1%2").arg(timeOffset < 0 ? QString() : QStringLiteral("+")).arg(timeOffset);

	dateTime.setTimeZone(QTimeZone::UTC);
	const QLocale locale(QLocale::English);
	return locale.toString(dateTime, QStringLiteral("MM/dd/yyyy hh:mm AP")) + timeZoneString;
}

QString PLSDateTime::timeStampToShortString(long timeStamp)
{
	if (timeStamp <= 0)
		return {};

	QDateTime dateTime = QDateTime::fromSecsSinceEpoch(timeStamp);
	dateTime.setTimeZone(QTimeZone::UTC);
	const QLocale locale(QLocale::English);
	return locale.toString(dateTime, QStringLiteral("MM/dd hh:mm AP"));
}

long PLSDateTime::timeStringToStamp(QString time)
{
	if (time.isEmpty())
		return 0;

	time.remove(QRegularExpression(QStringLiteral("\\.[0-9]+")));
	const QDateTime dateTime = QDateTime::fromString(time, QStringLiteral("yyyy-MM-dd'T'HH:mm:ss'Z'"));
	return static_cast<long>(dateTime.toSecsSinceEpoch() + QDateTime::currentDateTime().offsetFromUtc());
}

long PLSDateTime::getNowTimeStamp()
{
	return static_cast<long>(QDateTime::currentDateTime().toSecsSinceEpoch());
}

bool PLSDateTime::isToday(qint64 timestamp)
{
	return QDateTime::fromSecsSinceEpoch(timestamp).date() == QDateTime::currentDateTime().date();
}
