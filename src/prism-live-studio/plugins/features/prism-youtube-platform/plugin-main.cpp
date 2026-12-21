/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "YouTubeConfig.h"
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <libprism.h>
#include <liblog.h>
#include <InstanceManager.h>

#include "YouTubePlatform.h"
#include "PLSYoutubeChannelDockManager.h"

PLS_DECLARE_MODULE()
OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("prism-youtube-platform", "en-US")
MODULE_EXPORT const char *obs_module_description(void)
{
	return "PRISM youtube channel";
}

const char *obs_module_name()
{
	return "prism-youtube-platform";
}

bool obs_module_load(void)
{
	if (!youtube::configured()) {
		PLS_INFO("prism-youtube-platform", "Platform configuration is unavailable; skipping platform registration");
		return true;
	}
	pls_init_css();
	const auto platform = std::make_shared<YouTubePlatform>();
	pls_register_instance(platform);
	PLSYoutubeChannelDockManager::registerLifecycleCallbacks();
	return true;
}

void obs_module_unload(void)
{
	if (!youtube::configured())
		return;
	PLSYoutubeChannelDockManager::unregisterLifecycleCallbacks();
	// Defensive cleanup in case neither logout() nor the OBS_FRONTEND_EVENT_EXIT callback tore the
	// docks down before shutdown.
	PLSYoutubeChannelDockManager::destroyDocks();
}
