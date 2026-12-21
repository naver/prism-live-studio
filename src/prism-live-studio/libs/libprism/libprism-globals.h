/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef LIBPRISM_GLOBALS_H
#define LIBPRISM_GLOBALS_H

#include <qglobal.h>

#ifdef Q_OS_WIN
#ifdef LIBPRISM_LIB
#define LIBPRISM_API Q_DECL_EXPORT
#else
#define LIBPRISM_API Q_DECL_IMPORT
#endif
#else
#define LIBPRISM_API
#endif

#endif // !LIBPRISM_GLOBALS_H
