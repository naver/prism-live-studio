/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once
#include "obs.h"
#include "util/c99defs.h"

#ifdef __cplusplus
extern "C" {
#endif

EXPORT bool pls_is_from_prism_module(const char *plugin_id);

// Control source visibility in the "Add Source" popup menu.
// By default all registered PRISM sources are visible. Call from any thread.
EXPORT void pls_set_source_menu_visible(const char *plugin_id, bool visible);
EXPORT bool pls_is_source_menu_visible(const char *plugin_id);

#ifdef __cplusplus
}
#endif
