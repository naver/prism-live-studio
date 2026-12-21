/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <libprism.h>
#include <libutils-api.h>
#include <EventBus.h>
#include <pls-net-url.hpp>

#include "FacebookPlatform.h"

PLS_DECLARE_MODULE()
OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("prism-facebook-platform", "en-US")

namespace {
std::shared_ptr<pls::FacebookPlatform> g_facebookPlatform;
QMetaObject::Connection g_startFailedConnection;
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return "PRISM Facebook Channel Plugin";
}

const char *obs_module_name()
{
	return "prism-facebook-platform";
}

bool obs_module_load(void)
{
	if (!pls::facebookPlatformConfigured()) {
		blog(LOG_INFO, "[prism-facebook-platform] Provider is disabled until credentials and HTTPS endpoints are configured");
		return true;
	}
	pls_init_css();

	// Register Facebook platform
	g_facebookPlatform = std::make_shared<pls::FacebookPlatform>();
	pls_register_instance(g_facebookPlatform);
	const std::weak_ptr<pls::FacebookPlatform> weakPlatform = g_facebookPlatform;
	g_startFailedConnection = QObject::connect(pls_event_bus(), &pls::EventBus::prismLiveStartFailed, PLSFaceBookRquest, [weakPlatform](bool recovery) {
		pls_check_app_exiting();
		if (recovery)
			return;
		if (const auto platform = weakPlatform.lock())
			platform->onAllPrepareLive(false);
	});

	return true;
}

void obs_module_unload(void)
{
	QObject::disconnect(g_startFailedConnection);
	if (g_facebookPlatform)
		pls_unregister_instance(g_facebookPlatform);
	g_facebookPlatform.reset();
}
