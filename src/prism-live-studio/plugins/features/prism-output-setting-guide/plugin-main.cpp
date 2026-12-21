/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include <obs-module.h>
#include <libprism.h>
#include <InstanceManager.h>

#include "PLSOutputSettingGuideInterface.h"

PLS_DECLARE_MODULE()
OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("prism-output-setting-guide", "en-US")

namespace {
std::shared_ptr<pls::IOutputSettingGuide> g_outputSettingGuide;
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return "PRISM output setting guide";
}

const char *obs_module_name()
{
	return "prism-output-setting-guide";
}

bool obs_module_load(void)
{
	pls_init_css();
	g_outputSettingGuide = createOutputSettingGuideInterface();
	pls_register_instance(g_outputSettingGuide);
	return true;
}

void obs_module_unload(void)
{
	pls_unregister_instance(g_outputSettingGuide);
	g_outputSettingGuide.reset();
}
