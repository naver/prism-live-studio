/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include <obs-module.h>
#include <libprism.h>
#include <pls-net-url.hpp>

#include "BandPlatform.h"

PLS_DECLARE_MODULE()
OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("prism-band-platform", "en-US")

namespace {
std::shared_ptr<BandPlatform> g_bandPlatform;
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return "PRISM BAND platform";
}

const char *obs_module_name(void)
{
	return "prism-band-platform";
}

bool obs_module_load(void)
{
	if (!bandPlatformConfigured()) {
		blog(LOG_INFO, "[prism-band-platform] Provider is disabled until credentials and HTTPS endpoints are configured");
		return true;
	}
	pls_init_css();
	g_bandPlatform = std::make_shared<BandPlatform>();
	pls_register_instance(g_bandPlatform);
	return true;
}

void obs_module_unload(void)
{
	if (g_bandPlatform)
		pls_unregister_instance(g_bandPlatform);
	g_bandPlatform.reset();
}
