/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QString>
#include <obs-module.h>

namespace kick {
inline QString moduleText(const char *key, const char *fallback)
{
	const char *value = obs_module_text(key);
	const auto translated = value ? QString::fromUtf8(value) : QString{};
	return value && *value && translated != QString::fromUtf8(key) ? translated : QString::fromUtf8(fallback);
}

inline QString sessionExpiredMessage()
{
	return moduleText("Kick.Login.SessionExpired", "KICK login expired.");
}

inline QString tokenExpiredOrMessage(bool tokenExpired, const char *key, const char *fallback)
{
	return tokenExpired ? sessionExpiredMessage() : moduleText(key, fallback);
}
}
