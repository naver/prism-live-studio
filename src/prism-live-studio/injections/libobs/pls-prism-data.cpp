/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "pls-prism-data.h"
#include "obs.h"
#include "obs-module.h"
#include <assert.h>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <string>

namespace {
std::shared_mutex g_prismCacheMutex;
std::map<std::string, std::string> g_prismTextCache;
std::map<std::string, std::string> g_prismFileCache;
}

const char *pls_get_prism_text(const char *key)
{
	if (!key) {
		assert(false);
		return "";
	}

	{
		std::shared_lock lock(g_prismCacheMutex);
		auto iter = g_prismTextCache.find(key);
		if (iter != g_prismTextCache.end())
			return iter->second.c_str();
	}

	obs_module_t *mod = obs_get_module(PRISM_DATA_MODULE_NAME);
	if (!mod) {
		assert(false);
		return key;
	}

	std::string value = key;

	const char *translated_string = nullptr;
	bool is_found = obs_module_get_locale_string(mod, key, &translated_string);
	if (!is_found || !translated_string) {
		assert(false);
		blog(LOG_WARNING, "%s text of '%s' is not found in prism-data", __FUNCTION__, key);
	} else {
		value = translated_string;
	}

	std::unique_lock lock(g_prismCacheMutex);
	return g_prismTextCache.emplace(key, value).first->second.c_str();
}

const char *pls_get_prism_file(const char *file)
{
	if (!file) {
		assert(false);
		return "";
	}

	{
		std::shared_lock lock(g_prismCacheMutex);
		auto iter = g_prismFileCache.find(file);
		if (iter != g_prismFileCache.end())
			return iter->second.c_str();
	}

	obs_module_t *mod = obs_get_module(PRISM_DATA_MODULE_NAME);
	if (!mod) {
		assert(false);
		return "";
	}

	std::string value;
	char *path = obs_find_module_file(mod, file);
	if (!path) {
		assert(false);
		blog(LOG_WARNING, "%s file of '%s' is not found in prism-data", __FUNCTION__, file);
	} else {
		value = path;
		bfree(path);
	}

	std::unique_lock lock(g_prismCacheMutex);
	return g_prismFileCache.emplace(file, value).first->second.c_str();
}
