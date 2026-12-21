/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include <obs-module.h>
#include <liblog.h>
#include "pls-prism-data.h"
#include "add-source/SourceSelectReorder.h"
#include <obs-frontend-api.h>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("prism-data", "en-US")
MODULE_EXPORT const char *obs_module_description(void)
{
	return PRISM_DATA_MODULE_NAME;
}

const char *obs_module_name()
{
	return PRISM_DATA_MODULE_NAME;
}

static SourceSelectReorder *g_sourceSelectReorder = nullptr;
static void on_obs_frontend_event(enum obs_frontend_event event, void *)
{
	if (OBS_FRONTEND_EVENT_FINISHED_LOADING == event) {
		g_sourceSelectReorder = new SourceSelectReorder(QCoreApplication::instance());
		QCoreApplication::instance()->installEventFilter(g_sourceSelectReorder);
	}
}

bool obs_module_load(void)
{
	PLS_INFO(PRISM_LOG_MODULE, "[%s] %s module loaded", __FUNCTION__, PRISM_DATA_MODULE_NAME);
	obs_frontend_add_event_callback(on_obs_frontend_event, nullptr);
	return true;
}

void obs_module_unload(void)
{
	PLS_INFO(PRISM_LOG_MODULE, "[%s] %s module unloaded", __FUNCTION__, PRISM_DATA_MODULE_NAME);
	obs_frontend_remove_event_callback(on_obs_frontend_event, nullptr);

	if (g_sourceSelectReorder) {
		QCoreApplication::instance()->removeEventFilter(g_sourceSelectReorder);
		g_sourceSelectReorder->deleteLater();
		g_sourceSelectReorder = nullptr;
	}
}
