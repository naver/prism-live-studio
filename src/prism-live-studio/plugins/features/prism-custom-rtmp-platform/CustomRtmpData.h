/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef CUSTOMRTMPDATA_H
#define CUSTOMRTMPDATA_H

#include <QString>

enum class CustomRtmpDialogMode { Add, Edit };

struct CustomRtmpCheckResult {
	bool success = false;
	bool isTokenExpired = false;
	QString errorMessage;
};

#endif // CUSTOMRTMPDATA_H
