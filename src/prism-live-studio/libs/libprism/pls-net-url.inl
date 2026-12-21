#include "pls-net-url.hpp"

// Set your own platform endpoints and client credentials here before building.

// YouTube
const QString YOUTUBE_CLIENT_ID = QStringLiteral("");
const QString YOUTUBE_CLIENT_SECRET = QStringLiteral("");
const QString CHANNEL_YOUTUBE_LOGIN_URL = QStringLiteral("");
const QString YOUTUBE_OAUTH_SCOPE = QStringLiteral("");          // OAuth scope URI requested for this client.
const QString g_plsGoogleApiHost = QStringLiteral("");           // API origin used for thumbnail uploads, without a trailing slash.
const QString g_plsYoutubeAPIHost = QStringLiteral("");          // Data API base, including its version, without a trailing slash.
const QString g_plsYoutubeAPIToken = QStringLiteral("");         // OAuth token endpoint.
const QString g_plsYoutubeShareHost = QStringLiteral("");        // Public website origin, without a trailing slash.
const QString g_plsYoutubeShareUrl = QStringLiteral("");         // %1: video ID.
const QString g_plsYoutubeStudioManagerUrl = QStringLiteral(""); // %1: video ID.
const QString g_plsYoutubeChatRemoteUrl = QStringLiteral("");    // %1: video ID.
const QString g_plsYoutubeLiveControlUrl = QStringLiteral("");   // %1: channel ID.
const QString g_plsYoutubeStudioChannelUrl = QStringLiteral(""); // %1: channel ID.
const QString g_plsYoutubeCreateChannelUrl = QStringLiteral("");
const QString g_plsYoutubeDashboardUrl = QStringLiteral("");
const QString g_plsYoutubeFeaturesUrl = QStringLiteral("");
const QString g_youtubeUrl = g_plsYoutubeShareHost;
const QString g_plsYoutubeLiveHelpUrl = QStringLiteral("");
const QString g_plsYoutubePrismHelpUrl = QStringLiteral("");

// Twitch
const QString TWITCH_CLIENT_ID = QStringLiteral("");
const QString TWITCH_CLIENT_SECRET = QStringLiteral("");
const QString CHANNEL_TWITCH_LOGIN_URL = QStringLiteral("");
const QString CHANNEL_TWITCH_URL = QStringLiteral(""); // Helix users endpoint.
const QString g_plsTwitchAPIHost = QStringLiteral(""); // Helix API base, without a trailing slash.
const QString g_plsTwitchAuthTokenUrl = QStringLiteral("");
const QString g_plsTwitchValidateTokenUrl = QStringLiteral("");
const QString g_plsTwitchIngestServersUrl = QStringLiteral("");
const QString g_plsTwitchApiHostUrl = QStringLiteral("");   // Public website origin, without a trailing slash.
const QString g_plsTwitchChatUrl = QStringLiteral("");      // %1: channel login.
const QString g_plsTwitchDashboardUrl = QStringLiteral(""); // %1: channel login.
const QString g_plsTwitchContentClassificationHelpUrl = QStringLiteral("");
const QString g_plsTwitchBrandedContentHelpUrl = QStringLiteral("");
const QString g_plsTwitchTermsUrl = QStringLiteral("");

// Facebook
const QString CHANNEL_FACEBOOK_CLIENT_ID = QStringLiteral("");
const QString CHANNEL_FACEBOOK_SECRET = QStringLiteral("");
const QString CHANNEL_FACEBOOK_LOGIN_URL = QStringLiteral("");
const QString FACEBOOK_GRAPHA_DOMAIN = QStringLiteral("");          // Versioned Graph API base, with a trailing slash.
const QString FACEBOOK_STREAMING_GRAPH_DOMAIN = QStringLiteral(""); // Streaming Graph API base, with a trailing slash.
const QString FACEBOOK_AUTH_TOKEN_URL = QStringLiteral("");         // OAuth token endpoint.

// BAND
const QString CHANNEL_BAND_ID = QStringLiteral("");
const QString CHANNEL_BAND_SECRET = QStringLiteral("");
const QString CHANNEL_BAND_LOGIN = QStringLiteral("");
const QString CHANNEL_BAND_AUTH = QStringLiteral("");          // %1: authorization code.
const QString CHANNEL_BAND_REFRESH_TOKEN = QStringLiteral(""); // %1: refresh token.
const QString CHANNEL_BAND_USER_PROFILE = QStringLiteral("");
const QString CHANNEL_BAND_CATEGORY = QStringLiteral("");
const QString CHANNEL_BAND_HOME_URL = QStringLiteral("");

// KICK
const QString CHANNEL_KICK_ID = QStringLiteral("");
const QString CHANNEL_KICK_SECRET = QStringLiteral("");
const QString CHANNEL_KICK_REDIRECTURL = QStringLiteral(""); // Registered HTTP loopback callback.
const QString CHANNEL_KICK_API = QStringLiteral("");         // %1: API route.
const QString CHANNEL_KICK_LOGIN = QStringLiteral("");
const QString CHANNEL_KICK_TOKEN_URL = QStringLiteral("");
const QString CHANNEL_KICK_SHARE_URL = QStringLiteral(""); // %1: encoded channel slug.
const QString CHANNEL_KICK_CHAT_URL = QStringLiteral("");  // %1: encoded channel login.

// Social sharing
const QString g_facebookShareUrl = QStringLiteral(""); // %1: encoded broadcast URL.
const QString g_twitterShareUrl = QStringLiteral("");  // %1: encoded text, %2: encoded broadcast URL.
