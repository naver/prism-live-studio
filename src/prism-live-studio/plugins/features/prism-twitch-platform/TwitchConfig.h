/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QUrl>
#include <pls-net-url.hpp>

namespace twitch {
inline bool configured()
{
	static const bool available = !TWITCH_CLIENT_ID.trimmed().isEmpty() && !TWITCH_CLIENT_SECRET.trimmed().isEmpty() &&
				      pls::platform_url::isHttps(QUrl(CHANNEL_TWITCH_LOGIN_URL, QUrl::StrictMode)) && pls::platform_url::isHttps(QUrl(CHANNEL_TWITCH_URL, QUrl::StrictMode)) &&
				      pls::platform_url::isHttps(QUrl(g_plsTwitchAPIHost, QUrl::StrictMode)) && pls::platform_url::isHttps(QUrl(g_plsTwitchAuthTokenUrl, QUrl::StrictMode)) &&
				      pls::platform_url::isHttps(QUrl(g_plsTwitchValidateTokenUrl, QUrl::StrictMode));
	return available;
}
} // namespace twitch
