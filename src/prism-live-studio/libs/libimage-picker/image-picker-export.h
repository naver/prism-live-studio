/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#if defined(_WIN32)
#if defined(LIBIMAGE_PICKER_LIB)
#define LIBIMAGE_PICKER_API __declspec(dllexport)
#else
#define LIBIMAGE_PICKER_API __declspec(dllimport)
#endif
#else
#define LIBIMAGE_PICKER_API __attribute__((visibility("default")))
#endif
