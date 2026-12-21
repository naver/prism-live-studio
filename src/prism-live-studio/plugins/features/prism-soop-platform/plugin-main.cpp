/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "SoopPlatform.h"

#include <libprism.h>
#include <obs-module.h>

PLS_DECLARE_MODULE()
OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("prism-soop-platform", "en-US")

namespace {
std::shared_ptr<SoopPlatform> platform;
}

const char *obs_module_name(void)
{
	return "prism-soop-platform";
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return "PRISM SOOP platform";
}

bool obs_module_load(void)
{
	pls_init_css();
	platform = std::make_shared<SoopPlatform>();
	pls_register_instance(platform);
	return true;
}

void obs_module_unload(void)
{
	pls_unregister_instance(platform);
	platform.reset();
}
