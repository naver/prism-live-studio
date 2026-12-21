/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include <libprism.h>
#include <obs-module.h>

#include "CustomRtmpPlatform.h"

namespace {
std::shared_ptr<CustomRtmpPlatform> g_customRtmpPlatform;
}

PLS_DECLARE_MODULE()
OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("prism-custom-rtmp-platform", "en-US")

MODULE_EXPORT const char *obs_module_description(void)
{
	return "PRISM custom RTMP UI framework";
}

const char *obs_module_name()
{
	return "prism-custom-rtmp-platform";
}

bool obs_module_load(void)
{
	pls_init_css();
	g_customRtmpPlatform = std::make_shared<CustomRtmpPlatform>();
	pls_register_instance(g_customRtmpPlatform);
	return true;
}

void obs_module_unload(void)
{
	if (g_customRtmpPlatform)
		pls_unregister_instance(g_customRtmpPlatform);
	g_customRtmpPlatform.reset();
}
