/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <libprism.h>
#include "KickPlatform.h"
#include "KickAuth.h"
#include <QUrl>
#include "KickLoginDialog.h"

PLS_DECLARE_MODULE()
OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("prism-kick-platform", "en-US")

namespace {
std::shared_ptr<KickPlatform> g_platform;
bool g_frontendExitHandled = false;

void kickFrontendEvent(enum obs_frontend_event event, void *)
{
	if (event != OBS_FRONTEND_EVENT_EXIT || g_frontendExitHandled)
		return;
	g_frontendExitHandled = true;
	if (g_platform)
		g_platform->prepareFrontendExit();
	obs_frontend_remove_event_callback(kickFrontendEvent, nullptr);
}
}

const char *obs_module_name(void)
{
	return "prism-kick-platform";
}
MODULE_EXPORT const char *obs_module_description(void)
{
	return "PRISM KICK platform";
}
bool obs_module_load(void)
{
	if (!kickPlatformConfigured()) {
		blog(LOG_INFO, "[prism-kick-platform] Provider is disabled until credentials, HTTPS endpoints and a loopback callback are configured");
		return true;
	}
	pls_init_css();
	g_frontendExitHandled = false;
	g_platform = std::make_shared<KickPlatform>();
	pls_register_instance(g_platform);
	obs_frontend_add_event_callback(kickFrontendEvent, nullptr);
	return true;
}
void obs_module_unload(void)
{
	if (g_platform && !g_frontendExitHandled)
		obs_frontend_remove_event_callback(kickFrontendEvent, nullptr);
	if (g_platform)
		pls_unregister_instance(g_platform);
	g_platform.reset();
	destroyKickCookieManager();
}
