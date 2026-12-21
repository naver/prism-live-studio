/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <obs-frontend-api.h>

#include <qstring.h>

// Frontend-locale lookup shared by the plugin's widgets: reuse the strings OBS
// already ships in every maintained language instead of adding plugin keys;
// only genuinely new wording gets its own plugin locale key.
inline QString frontendText(const char *key, const char *fallback)
{
	const char *text = obs_frontend_get_locale_string(key);
	return (text && *text) ? QString::fromUtf8(text) : QString::fromUtf8(fallback);
}
