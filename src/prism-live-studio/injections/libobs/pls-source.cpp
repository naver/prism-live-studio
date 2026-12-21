/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "pls-source.h"

#include "util/platform.h"

#include <map>
#include <mutex>
#include <shared_mutex>
#include <string>

namespace {
std::map<std::string, bool> g_sourceMenuVisible;
std::shared_mutex g_pluginInterfacesMutex;

std::map<std::string, bool> g_prismModuleCache;
std::shared_mutex g_prismModuleCacheMutex;
}

bool pls_is_from_prism_module(const char *plugin_id)
{
	if (!plugin_id)
		return false;

	{
		std::shared_lock lock(g_prismModuleCacheMutex);
		auto iter = g_prismModuleCache.find(plugin_id);
		if (iter != g_prismModuleCache.end())
			return iter->second;
	}

	obs_module_t *module = obs_source_get_module(plugin_id);
	void *module_lib = module ? obs_get_module_lib(module) : nullptr;
	const bool is_from_prism_module = module_lib && os_dlsym(module_lib, "pls_module_get_instance_manager");

	std::unique_lock lock(g_prismModuleCacheMutex);
	auto iter = g_prismModuleCache.emplace(plugin_id, is_from_prism_module).first;
	return iter->second;
}

void pls_set_source_menu_visible(const char *plugin_id, bool visible)
{
	if (!plugin_id)
		return;

	std::unique_lock lock(g_pluginInterfacesMutex);
	g_sourceMenuVisible[plugin_id] = visible;
}

bool pls_is_source_menu_visible(const char *plugin_id)
{
	if (!plugin_id)
		return true;

	std::shared_lock lock(g_pluginInterfacesMutex);
	auto iter = g_sourceMenuVisible.find(plugin_id);
	return iter == g_sourceMenuVisible.end() || iter->second;
}
