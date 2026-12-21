/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QUrl>
#include <pls-net-url.hpp>

namespace youtube {
inline bool configured()
{
	static const bool available = !YOUTUBE_CLIENT_ID.trimmed().isEmpty() && !YOUTUBE_CLIENT_SECRET.trimmed().isEmpty() && !YOUTUBE_OAUTH_SCOPE.trimmed().isEmpty() &&
				      pls::platform_url::isHttps(QUrl(CHANNEL_YOUTUBE_LOGIN_URL, QUrl::StrictMode)) && pls::platform_url::isHttps(QUrl(g_plsYoutubeAPIHost, QUrl::StrictMode)) &&
				      pls::platform_url::isHttps(QUrl(g_plsYoutubeAPIToken, QUrl::StrictMode));
	return available;
}
} // namespace youtube
