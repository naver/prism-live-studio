/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QString>

#include "libprism-globals.h"

class LIBPRISM_API PLSDateTime {
public:
	static QString timeStampToUTCString(qint64 timeStamp);
	static QString timeStampToShortString(long timeStamp);
	static long timeStringToStamp(QString time);
	static long getNowTimeStamp();
	static bool isToday(qint64 timestamp);
};
