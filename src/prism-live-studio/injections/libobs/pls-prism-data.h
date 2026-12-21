/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once
#include "util/c99defs.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PRISM_DATA_MODULE_NAME "prism-data"

// This function will not return NULL. It will return "" if {key} is NULL,
// {key} will be returned if value is not found in ini
EXPORT const char *pls_get_prism_text(const char *key);

// {file}: eg "resources/images/test.svg"
// return: eg "../../data/obs-plugins/prism-data/resources/images/test.svg"
EXPORT const char *pls_get_prism_file(const char *file);

#ifdef __cplusplus
}
#endif
