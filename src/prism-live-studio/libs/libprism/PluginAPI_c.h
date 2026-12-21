/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLUGINAPI_C_H
#define PLUGINAPI_C_H

#include <obs-module.h>
#include <util/platform.h>

#include "IInterface_c.h"

// clang-format off
#define PLS_CORE_MOUDLES "prism-logo", "prism-main-view"
#define pls_module_query_instance_c(iid) _query_module_instance_c(iid)
// clang-format on

static inline void *_get_module_lib(const char *name)
{
	obs_module_t *mod = obs_get_module(name);
	if (mod)
		return obs_get_module_lib(mod);
	return NULL;
}
static inline void *_get_any_module_lib()
{
	const char *mod_names[] = {PLS_CORE_MOUDLES};
	for (size_t i = 0, count = sizeof(mod_names) / sizeof(mod_names[0]); i < count; ++i) {
		void *lib = _get_module_lib(mod_names[i]);
		if (lib)
			return lib;
	}
	return NULL;
}
static inline bool _check_core_modules()
{
	const char *mod_names[] = {PLS_CORE_MOUDLES};
	for (size_t i = 0, count = sizeof(mod_names) / sizeof(mod_names[0]); i < count; ++i)
		if (!_get_module_lib(mod_names[i])) {
			blog(LOG_ERROR, "Required PRISM core module is missing: %s", mod_names[i]);
			return false;
		}
	return true;
}

typedef void *(*pls_module_query_instance_by_iid_t)(enum PLSIID iid);
static inline void *_query_module_instance_c(enum PLSIID iid)
{
	void *lib = _get_any_module_lib();
	if (!lib)
		return NULL;

	pls_module_query_instance_by_iid_t pls_module_query_instance_by_iid = (pls_module_query_instance_by_iid_t)os_dlsym(lib, "pls_module_query_instance_by_iid");
	if (pls_module_query_instance_by_iid)
		return pls_module_query_instance_by_iid(iid);
	return NULL;
}

#endif // PLUGINAPI_C_H
