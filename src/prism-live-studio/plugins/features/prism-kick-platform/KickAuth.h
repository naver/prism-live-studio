/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QHostAddress>
#include <QString>
#include <QUrl>
#include <QUrlQuery>
#include <pls-net-url.hpp>

inline QString kickOAuthClientId()
{
	return CHANNEL_KICK_ID;
}
inline QString kickOAuthRedirectUri()
{
	return CHANNEL_KICK_REDIRECTURL;
}

inline QString kickOAuthClientSecret()
{
	return CHANNEL_KICK_SECRET;
}

inline bool kickOAuthRedirectValid()
{
	const QUrl url(kickOAuthRedirectUri(), QUrl::StrictMode);
	if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty() || url.hasFragment())
		return false;
	const QUrlQuery query(url);
	for (const auto &key : {QStringLiteral("state"), QStringLiteral("code"), QStringLiteral("error"), QStringLiteral("error_description")}) {
		if (query.hasQueryItem(key))
			return false;
	}
	const bool loopback = url.host() == QStringLiteral("localhost") || QHostAddress(url.host()).isLoopback();
	return url.scheme() == QStringLiteral("https") || (url.scheme() == QStringLiteral("http") && loopback);
}

inline bool kickPlatformConfigured()
{
	if (kickOAuthClientId().isEmpty() || kickOAuthClientSecret().isEmpty() || !kickOAuthRedirectValid())
		return false;
	const QUrl callback(kickOAuthRedirectUri());
	if (callback.scheme() != QStringLiteral("http") ||
	    (callback.host() != QStringLiteral("127.0.0.1") && callback.host() != QStringLiteral("localhost") && callback.host() != QStringLiteral("::1")))
		return false;
	return !pls::platform_url::expanded(CHANNEL_KICK_API, QStringLiteral("users")).isEmpty() && !pls::platform_url::configured(CHANNEL_KICK_LOGIN).isEmpty() &&
	       !pls::platform_url::configured(CHANNEL_KICK_TOKEN_URL).isEmpty();
}
