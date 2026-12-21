/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QString>
#include <QUrl>
#include "libprism-globals.h"

inline constexpr int PRISM_NET_REQUEST_TIMEOUT = 15000;
inline constexpr int PRISM_NET_DOWNLOAD_TIMEOUT = 30000;

namespace pls::platform_url {
inline bool isHttps(const QUrl &url)
{
	return url.isValid() && url.scheme() == QStringLiteral("https") && !url.host().isEmpty() && url.userInfo().isEmpty();
}

inline QString configured(const QString &value)
{
	return isHttps(QUrl(value, QUrl::StrictMode)) ? value : QString{};
}

inline QString expanded(const QString &pattern, const QString &value)
{
	if (value.isEmpty() || !pattern.contains(QStringLiteral("%1")))
		return {};
	return configured(pattern.arg(QString::fromLatin1(QUrl::toPercentEncoding(value))));
}
} // namespace pls::platform_url

// YouTube
LIBPRISM_API extern const QString YOUTUBE_CLIENT_ID;
LIBPRISM_API extern const QString YOUTUBE_CLIENT_SECRET;
LIBPRISM_API extern const QString CHANNEL_YOUTUBE_LOGIN_URL;
LIBPRISM_API extern const QString YOUTUBE_OAUTH_SCOPE;
LIBPRISM_API extern const QString g_plsGoogleApiHost;
LIBPRISM_API extern const QString g_plsYoutubeAPIHost;
LIBPRISM_API extern const QString g_plsYoutubeAPIToken;
LIBPRISM_API extern const QString g_plsYoutubeShareHost;
LIBPRISM_API extern const QString g_plsYoutubeShareUrl;
LIBPRISM_API extern const QString g_plsYoutubeStudioManagerUrl;
LIBPRISM_API extern const QString g_plsYoutubeChatRemoteUrl;
LIBPRISM_API extern const QString g_plsYoutubeLiveControlUrl;
LIBPRISM_API extern const QString g_plsYoutubeStudioChannelUrl;
LIBPRISM_API extern const QString g_plsYoutubeCreateChannelUrl;
LIBPRISM_API extern const QString g_plsYoutubeDashboardUrl;
LIBPRISM_API extern const QString g_plsYoutubeFeaturesUrl;
LIBPRISM_API extern const QString g_youtubeUrl;
LIBPRISM_API extern const QString g_plsYoutubeLiveHelpUrl;
LIBPRISM_API extern const QString g_plsYoutubePrismHelpUrl;

// Twitch
LIBPRISM_API extern const QString TWITCH_CLIENT_ID;
LIBPRISM_API extern const QString TWITCH_CLIENT_SECRET;
LIBPRISM_API extern const QString CHANNEL_TWITCH_LOGIN_URL;
LIBPRISM_API extern const QString CHANNEL_TWITCH_URL;
LIBPRISM_API extern const QString g_plsTwitchAPIHost;
LIBPRISM_API extern const QString g_plsTwitchAuthTokenUrl;
LIBPRISM_API extern const QString g_plsTwitchValidateTokenUrl;
LIBPRISM_API extern const QString g_plsTwitchIngestServersUrl;
LIBPRISM_API extern const QString g_plsTwitchApiHostUrl;
LIBPRISM_API extern const QString g_plsTwitchChatUrl;
LIBPRISM_API extern const QString g_plsTwitchDashboardUrl;
LIBPRISM_API extern const QString g_plsTwitchContentClassificationHelpUrl;
LIBPRISM_API extern const QString g_plsTwitchBrandedContentHelpUrl;
LIBPRISM_API extern const QString g_plsTwitchTermsUrl;

// Facebook
LIBPRISM_API extern const QString CHANNEL_FACEBOOK_CLIENT_ID;
LIBPRISM_API extern const QString CHANNEL_FACEBOOK_SECRET;
LIBPRISM_API extern const QString CHANNEL_FACEBOOK_LOGIN_URL;
LIBPRISM_API extern const QString FACEBOOK_GRAPHA_DOMAIN;
LIBPRISM_API extern const QString FACEBOOK_STREAMING_GRAPH_DOMAIN;
LIBPRISM_API extern const QString FACEBOOK_AUTH_TOKEN_URL;

// BAND
LIBPRISM_API extern const QString CHANNEL_BAND_ID;
LIBPRISM_API extern const QString CHANNEL_BAND_SECRET;
LIBPRISM_API extern const QString CHANNEL_BAND_LOGIN;
LIBPRISM_API extern const QString CHANNEL_BAND_AUTH;
LIBPRISM_API extern const QString CHANNEL_BAND_REFRESH_TOKEN;
LIBPRISM_API extern const QString CHANNEL_BAND_USER_PROFILE;
LIBPRISM_API extern const QString CHANNEL_BAND_CATEGORY;
LIBPRISM_API extern const QString CHANNEL_BAND_HOME_URL;

// KICK
LIBPRISM_API extern const QString CHANNEL_KICK_ID;
LIBPRISM_API extern const QString CHANNEL_KICK_SECRET;
LIBPRISM_API extern const QString CHANNEL_KICK_REDIRECTURL;
LIBPRISM_API extern const QString CHANNEL_KICK_API;
LIBPRISM_API extern const QString CHANNEL_KICK_LOGIN;
LIBPRISM_API extern const QString CHANNEL_KICK_TOKEN_URL;
LIBPRISM_API extern const QString CHANNEL_KICK_SHARE_URL;
LIBPRISM_API extern const QString CHANNEL_KICK_CHAT_URL;

// Social sharing
LIBPRISM_API extern const QString g_facebookShareUrl;
LIBPRISM_API extern const QString g_twitterShareUrl;
