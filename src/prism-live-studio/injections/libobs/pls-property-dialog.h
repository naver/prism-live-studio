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

typedef void (*close_property_t)(bool *all_closed);

// you must call below functions in UI thread

// called from exe project
EXPORT void pls_handle_close_obs_property_request(close_property_t cb);
EXPORT void pls_close_prism_property_dialog(bool *all_closed);

// called from libsource-property
EXPORT void pls_handler_close_prism_property_request(close_property_t cb);
EXPORT void pls_close_obs_property_dialog(bool *all_closed);

#ifdef __cplusplus
}
#endif