/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#ifdef _WIN32
#include <windows.h>
#include <QString>

bool writeLocalBlockDump(const QString &filename, HANDLE exitEvent);
#endif
