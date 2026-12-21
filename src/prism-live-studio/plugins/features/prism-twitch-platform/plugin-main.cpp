/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include <memory>

#include "TwitchConfig.h"
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <liblog.h>
#include <libprism.h>

#include "TwitchPlatform.h"

PLS_DECLARE_MODULE()
OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("prism-twitch-platform", "en-US")

namespace {
std::shared_ptr<TwitchPlatform> g_twitchPlatform;
bool g_frontendExitHandled = false;

void twitchFrontendEvent(enum obs_frontend_event event, void *)
{
	if (event != OBS_FRONTEND_EVENT_EXIT || g_frontendExitHandled)
		return;
	g_frontendExitHandled = true;
	if (g_twitchPlatform)
		g_twitchPlatform->prepareFrontendExit();
	obs_frontend_remove_event_callback(twitchFrontendEvent, nullptr);
}
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return "PRISM Twitch platform";
}

const char *obs_module_name()
{
	return "prism-twitch-platform";
}

bool obs_module_load(void)
{
	if (!twitch::configured()) {
		PLS_INFO("prism-twitch-platform", "Platform configuration is unavailable; skipping platform registration");
		return true;
	}
	pls_init_css();
	g_frontendExitHandled = false;
	g_twitchPlatform = std::make_shared<TwitchPlatform>();
	pls_register_instance(g_twitchPlatform);
	obs_frontend_add_event_callback(twitchFrontendEvent, nullptr);
	return true;
}

void obs_module_post_load(void)
{
	if (g_twitchPlatform)
		g_twitchPlatform->downloadIngestServers();
}

void obs_module_unload(void)
{
	if (!g_twitchPlatform)
		return;
	if (!g_frontendExitHandled)
		obs_frontend_remove_event_callback(twitchFrontendEvent, nullptr);
	if (g_twitchPlatform)
		pls_unregister_instance(g_twitchPlatform);
	g_twitchPlatform.reset();
}
