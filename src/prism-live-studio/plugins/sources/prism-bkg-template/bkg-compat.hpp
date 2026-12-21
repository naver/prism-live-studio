/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include "liblog.h"

#define BKG_LOG_MODULE "background-template"

#define PLS_PLUGIN_ERROR(format, ...) PLS_ERROR(BKG_LOG_MODULE, format, ##__VA_ARGS__)
#define PLS_PLUGIN_WARN(format, ...) PLS_WARN(BKG_LOG_MODULE, format, ##__VA_ARGS__)
#define PLS_PLUGIN_INFO(format, ...) PLS_INFO(BKG_LOG_MODULE, format, ##__VA_ARGS__)
#define PLS_PLUGIN_DEBUG(format, ...) PLS_DEBUG(BKG_LOG_MODULE, format, ##__VA_ARGS__)
