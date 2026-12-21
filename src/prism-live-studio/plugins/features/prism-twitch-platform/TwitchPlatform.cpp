/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "TwitchPlatform.h"
#include "TwitchConfig.h"

#include "TwitchApi.h"
#include "TwitchChannel.h"
#include "TwitchChatController.h"
#include "TwitchErrorPresenter.h"


#include <QBuffer>
#include <QCoreApplication>
#include <QDateTime>
#include <QImageReader>
#include <QJsonArray>
#include <QMainWindow>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QTextBoundaryFinder>
#include <QThread>
#include <QUrl>

#include <algorithm>
#include <utility>

#include <IChannelDashboard.h>
#include <ChannelAuthorization.h>
#include <InstanceManager.h>
#include <liblog.h>
#include <libprism.h>
#include <libutils-api.h>
#include <pls-net-url.hpp>
#include <obs.h>
#include <obs-frontend-api.h>
#include <obs-module.h>

namespace {
constexpr auto kTwitchIngestCachePath = "/plugin_config/rtmp-services/twitch_ingests.json";

QWidget *mainWindow()
{
	return static_cast<QWidget *>(obs_frontend_get_main_window());
}

QWidget *resolvedParent(const QPointer<QWidget> &parent)
{
	auto *mainWin = mainWindow();
	if (mainWin)
		return mainWin;
	return parent ? parent.data() : nullptr;
}

QString firstString(const QJsonObject &object, std::initializer_list<const char *> keys)
{
	for (const auto *key : keys) {
		const QString value = object.value(QLatin1String(key)).toString();
		if (!value.isEmpty())
			return value;
	}
	return {};
}

QString twitchIngestCachePath()
{
	return pls_get_app_user_data_file_path_pn(QString::fromUtf8(kTwitchIngestCachePath), true);
}

const QStringList &writableContentClassificationLabelIds()
{
	static const QStringList ids = {
		QStringLiteral("DebatedSocialIssuesAndPolitics"),
		QStringLiteral("DrugsIntoxication"),
		QStringLiteral("SexualThemes"),
		QStringLiteral("ViolentGraphic"),
		QStringLiteral("Gambling"),
		QStringLiteral("ProfanityVulgarity"),
	};
	return ids;
}

bool isWritableContentClassificationLabel(const QString &id)
{
	return writableContentClassificationLabelIds().contains(id);
}

bool hasScope(const QJsonObject &validation, const QString &requiredScope)
{
	for (const auto &scope : validation.value(QStringLiteral("scopes")).toArray()) {
		if (scope.toString() == requiredScope)
			return true;
	}
	return false;
}

bool hasManageBroadcastScope(const QJsonObject &validation)
{
	return hasScope(validation, QStringLiteral("channel:manage:broadcast"));
}

TwitchApiError localApiError(const QString &operation, const QString &prismCode, const QString &message, int httpStatus = 0)
{
	TwitchApiError error;
	error.httpStatus = httpStatus;
	error.operation = operation;
	error.prismCode = prismCode;
	error.message = message;
	return error;
}

TwitchCategory parseCategory(const QJsonObject &object)
{
	return {object.value(QStringLiteral("id")).toString(), object.value(QStringLiteral("name")).toString(), object.value(QStringLiteral("box_art_url")).toString()};
}

QStringList parseSelectedContentClassificationLabels(const QJsonArray &array)
{
	QStringList result;
	for (const auto &value : array) {
		const QString id = value.isString() ? value.toString() : value.toObject().value(QStringLiteral("id")).toString();
		if (!id.isEmpty() && isWritableContentClassificationLabel(id) && !result.contains(id))
			result.append(id);
	}
	return result;
}

QString resolvedBoxArtUrl(QString url, const QSize &size)
{
	url.replace(QStringLiteral("{width}"), QString::number(qMax(1, size.width())));
	url.replace(QStringLiteral("{height}"), QString::number(qMax(1, size.height())));
	return url;
}

bool isValidTag(const QString &tag)
{
	static const QRegularExpression allowed(QStringLiteral("^[\\p{L}\\p{N}\\p{M}]+$"), QRegularExpression::UseUnicodePropertiesOption);
	static const QRegularExpression visible(QStringLiteral("[\\p{L}\\p{N}]"), QRegularExpression::UseUnicodePropertiesOption);
	QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, tag);
	finder.toStart();
	int length = 0;
	while (finder.toNextBoundary() >= 0)
		++length;
	return !tag.isEmpty() && length <= 25 && allowed.match(tag).hasMatch() && visible.match(tag).hasMatch();
}

int graphemeLength(const QString &text)
{
	QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
	finder.toStart();
	int length = 0;
	while (finder.toNextBoundary() >= 0)
		++length;
	return length;
}

std::optional<pls::PlatformChannelData> parseChannel(const QJsonObject &user, const QJsonObject &channel)
{
	pls::PlatformChannelData result;
	result.id = firstString(user, {"id"});
	result.name = firstString(user, {"display_name", "login"});
	const QString login = firstString(user, {"login"});
	if (result.id.isEmpty() || result.name.isEmpty() || login.isEmpty())
		return std::nullopt;

	result.raw.insert(QStringLiteral("login"), login);
	result.raw.insert(QStringLiteral("category"), firstString(channel, {"game_name"}));
	result.raw.insert(QStringLiteral("game_id"), channel.value(QStringLiteral("game_id")));
	result.raw.insert(QStringLiteral("title"), channel.value(QStringLiteral("title")).toString());
	result.raw.insert(QStringLiteral("broadcaster_language"), channel.value(QStringLiteral("broadcaster_language")));
	result.raw.insert(QStringLiteral("tags"), channel.value(QStringLiteral("tags")));
	result.raw.insert(QStringLiteral("content_classification_labels"), channel.value(QStringLiteral("content_classification_labels")));
	result.raw.insert(QStringLiteral("is_branded_content"), channel.value(QStringLiteral("is_branded_content")));
	result.raw.insert(QStringLiteral("shareUrl"), pls::platform_url::configured(g_plsTwitchApiHostUrl + QStringLiteral("/") + QString::fromUtf8(QUrl::toPercentEncoding(login))));
	return result;
}

QString firstObsTwitchServer()
{
	obs_properties_t *properties = obs_get_service_properties("rtmp_common");
	if (!properties)
		return {};

	obs_data_t *settings = obs_data_create();
	if (!settings) {
		obs_properties_destroy(properties);
		return {};
	}

	QStringList candidates;
	obs_property_t *services = obs_properties_get(properties, "service");
	if (services) {
		obs_data_set_string(settings, "service", "Twitch");
		obs_property_modified(services, settings);

		obs_property_t *servers = obs_properties_get(properties, "server");
		if (servers) {
			const size_t count = obs_property_list_item_count(servers);
			for (size_t index = 0; index < count; ++index) {
				const char *value = obs_property_list_item_string(servers, index);
				if (value)
					candidates.append(QString::fromUtf8(value));
			}
		}
	}

	obs_data_release(settings);
	obs_properties_destroy(properties);
	return twitch_prepare_live::firstRealStreamServer(candidates);
}
} // namespace

bool TwitchPlatform::TokenState::isValid() const
{
	return !accessToken.isEmpty() && (validUntilMs <= 0 || QDateTime::currentMSecsSinceEpoch() < validUntilMs);
}

QJsonObject TwitchPlatform::TokenState::toJson() const
{
	return {{QStringLiteral("access_token"), accessToken}, {QStringLiteral("refresh_token"), refreshToken},  {QStringLiteral("token_type"), tokenType},
		{QStringLiteral("expires_in"), expiresIn},     {QStringLiteral("create_time_ms"), createTimeMs}, {QStringLiteral("valid_until_ms"), validUntilMs}};
}

std::optional<TwitchPlatform::TokenState> TwitchPlatform::TokenState::fromJson(const QJsonObject &json, const TokenState *fallback)
{
	TokenState result;
	result.accessToken = json.value(QStringLiteral("access_token")).toString();
	if (result.accessToken.isEmpty())
		return std::nullopt;
	result.refreshToken = json.value(QStringLiteral("refresh_token")).toString();
	if (result.refreshToken.isEmpty() && fallback)
		result.refreshToken = fallback->refreshToken;
	result.tokenType = json.value(QStringLiteral("token_type")).toString(QStringLiteral("Bearer"));
	result.expiresIn = json.value(QStringLiteral("expires_in")).toVariant().toLongLong();
	result.createTimeMs = json.value(QStringLiteral("create_time_ms")).toVariant().toLongLong();
	result.validUntilMs = json.value(QStringLiteral("valid_until_ms")).toVariant().toLongLong();
	if (result.createTimeMs <= 0)
		result.createTimeMs = QDateTime::currentMSecsSinceEpoch();
	if (result.validUntilMs <= 0 && result.expiresIn > 0)
		result.validUntilMs = result.createTimeMs + qMax<qint64>(0, result.expiresIn - 180) * 1000;
	if (result.expiresIn <= 0)
		result.validUntilMs = 0;
	return result;
}

TwitchPlatform::TwitchPlatform() : m_api(std::make_shared<TwitchApi>()), m_chat(std::make_shared<TwitchChatController>()), m_categoryCoverCache(4096) {}

TwitchPlatform::~TwitchPlatform()
{
	m_destroying = true;
	deactivateAppliedData();
	if (m_api)
		m_api->abortAllRequests();
}

void TwitchPlatform::downloadIngestServers()
{
	if (!m_api || !pls::platform_url::isHttps(QUrl(g_plsTwitchIngestServersUrl, QUrl::StrictMode)))
		return;

	const auto requestId = m_api->requestIngestServers(
		[](const QJsonObject &response) {
			const auto ingests = response.value(QStringLiteral("ingests")).toArray();
			if (ingests.isEmpty()) {
				PLS_WARN("TwitchPlatform", "Twitch ingest response did not contain any servers");
				return;
			}

			QString error;
			const auto path = twitchIngestCachePath();
			if (!pls_write_json(path, response, &error)) {
				PLS_WARN("TwitchPlatform", "Failed to write Twitch ingest cache: path=%s, error=%s",
					 qUtf8Printable(path), qUtf8Printable(error));
			}
		},
		[](const TwitchApiError &error) {
			PLS_WARN("TwitchPlatform", "Failed to download Twitch ingests: operation=%s, status=%d",
				 qUtf8Printable(error.operation), error.httpStatus);
		});

	if (requestId == TwitchApi::InvalidRequestId)
		PLS_WARN("TwitchPlatform", "Failed to start Twitch ingest request");
}

pls::PlatformId TwitchPlatform::id() const
{
	return pls::PlatformId::Twitch;
}

QString TwitchPlatform::displayName() const
{
	return QStringLiteral("Twitch");
}

QStringList TwitchPlatform::syncName() const
{
	return {QStringLiteral("Twitch")};
}

QString TwitchPlatform::addChannelCardIcon(const QString &platformKey, pls::IOBSThemeAPIPtr theme) const
{
	Q_UNUSED(platformKey)
	Q_UNUSED(theme)
	return QStringLiteral("prism-twitch-platform:images/Dark/channel/btn_addch_twitch_on.svg");
}

QIcon TwitchPlatform::channelIcon(bool isError) const
{
	const char *relativePath = isError ? "resources/images/Dark/channel/ic-channel-twitch-error.svg" : "resources/images/Dark/channel/ic-channel-twitch-normal.svg";
	char *path = obs_module_file(relativePath);
	if (!path)
		return {};
	const QIcon icon(QString::fromUtf8(path));
	bfree(path);
	return icon;
}

void TwitchPlatform::login(pls::PlatformLoginSource source, QWidget *parent, std::function<void()> &&onChannelListLoading, std::function<void(pls::PlatformLoginResult)> &&ok,
			   std::function<void(pls::PlatformLoginError)> &&failed)
{
	const QPointer<QWidget> parentGuard(parent);
	if (source != pls::PlatformLoginSource::User || !twitch::configured()) {
		showMessage(resolvedParent(parentGuard), QStringLiteral("Twitch.Error.LoginUnavailable"), QStringLiteral("Twitch login service is unavailable."));
		if (failed) {
			pls::PlatformLoginError error;
			error.error.type = pls::PlatformError::Type::Other;
			error.error.handledByPlatform = true;
			error.error.prismCode = QStringLiteral("Twitch.Error.LoginUnavailable");
			error.error.message = QStringLiteral("Twitch login service is unavailable.");
			error.error.operation = QStringLiteral("login");
			failed(error);
		}
		return;
	}

	const quint64 generation = ++m_requestGeneration;
	const auto weakSelf = weak_from_this();

	pls::authorizeChannel(parent, QUrl(CHANNEL_TWITCH_LOGIN_URL), TWITCH_CLIENT_ID, QStringLiteral("channel:read:stream_key channel:manage:broadcast chat:read chat:edit"), {},
					[weakSelf, parentGuard, generation, onChannelListLoading = std::move(onChannelListLoading), ok = std::move(ok),
					 failed = std::move(failed)](const pls::ChannelAuthorizationResult &result) mutable {
						auto platform = weakSelf.lock();
						if (!platform || generation != platform->m_requestGeneration)
							return;
						pls_check_app_exiting();

						const bool canceled = result.canceled;
						if (!result.success || result.code.isEmpty()) {
							if (!canceled) {
								platform->showMessage(resolvedParent(parentGuard), QStringLiteral("Twitch.Error.Login"),
										      result.errorMessage.isEmpty() ? QStringLiteral("Twitch login failed.") : result.errorMessage);
							}
							if (failed) {
								pls::PlatformLoginError error;
								error.canceled = canceled;
								error.error.type = pls::PlatformError::Type::Other;
								error.error.handledByPlatform = !canceled;
								error.error.prismCode = QStringLiteral("Twitch.Error.Login");
								error.error.message = result.errorMessage;
								error.error.operation = QStringLiteral("login");
								failed(error);
							}
							return;
						}
						platform->loginWithCode(resolvedParent(parentGuard), generation, result.code, std::move(onChannelListLoading), std::move(ok), std::move(failed));
					});
}

void TwitchPlatform::loginWithCode(QWidget *parent, quint64 generation, const QString &code, std::function<void()> &&onChannelListLoading, std::function<void(pls::PlatformLoginResult)> &&ok,
				   std::function<void(pls::PlatformLoginError)> &&failed)
{
	const QPointer<QWidget> parentGuard(parent);
	const auto weakSelf = weak_from_this();
	auto failedPtr = std::make_shared<std::function<void(pls::PlatformLoginError)>>(std::move(failed));
	m_api->exchangeCode(
		code,
		[weakSelf, parentGuard, generation, onChannelListLoading = std::move(onChannelListLoading), ok = std::move(ok), failedPtr](const QJsonObject &response) mutable {
			auto platform = weakSelf.lock();
			if (!platform || generation != platform->m_requestGeneration)
				return;

			const QString accessToken = response.value(QStringLiteral("access_token")).toString();
			if (accessToken.isEmpty()) {
				TwitchApiError error;
				error.operation = QStringLiteral("authorization_code");
				error.message = QStringLiteral("Twitch token response did not contain an access token.");
				error.prismCode = QStringLiteral("Twitch.Error.InvalidResponse");
				platform->showApiError(resolvedParent(parentGuard), error);
				if (failedPtr && *failedPtr)
					(*failedPtr)(platform->makeLoginError(error, true));
				return;
			}

			platform->loginWithToken(resolvedParent(parentGuard), generation, response.value(QStringLiteral("token_type")).toString(), accessToken,
						 response.value(QStringLiteral("refresh_token")).toString(), response.value(QStringLiteral("expires_in")).toInteger(), std::move(onChannelListLoading),
						 std::move(ok), std::move(*failedPtr));
		},
		[weakSelf, parentGuard, generation, failedPtr](const TwitchApiError &error) mutable {
			auto platform = weakSelf.lock();
			if (!platform || generation != platform->m_requestGeneration)
				return;
			platform->showApiError(resolvedParent(parentGuard), error);
			if (failedPtr && *failedPtr)
				(*failedPtr)(platform->makeLoginError(error, true));
		});
}

void TwitchPlatform::loginWithToken(QWidget *parent, quint64 generation, const QString &tokenType, const QString &accessToken, const QString &refreshToken, qint64 expiresIn,
				    std::function<void()> &&onChannelListLoading, std::function<void(pls::PlatformLoginResult)> &&ok, std::function<void(pls::PlatformLoginError)> &&failed)
{
	const QPointer<QWidget> parentGuard(parent);
	TokenState token;
	token.accessToken = accessToken;
	token.refreshToken = refreshToken;
	token.tokenType = tokenType.isEmpty() ? QStringLiteral("Bearer") : tokenType;
	token.expiresIn = expiresIn;
	token.createTimeMs = QDateTime::currentMSecsSinceEpoch();
	token.validUntilMs = expiresIn > 0 ? token.createTimeMs + qMax<qint64>(0, expiresIn - 180) * 1000 : 0;
	const auto failure = failed;
	if (onChannelListLoading)
		onChannelListLoading();

	requestChannelsWithToken(
		token, generation,
		[weakSelf = weak_from_this(), parentGuard, ok = std::move(ok), failed = failure](const pls::PlatformState &state) mutable {
			auto platform = weakSelf.lock();
			if (!platform)
				return;
			if (state.channels.isEmpty()) {
				platform->showMessage(resolvedParent(parentGuard), QStringLiteral("Twitch.Error.NoChannel"), QStringLiteral("No Twitch channel was found."));
				if (failed) {
					pls::PlatformLoginError error;
					error.error.type = pls::PlatformError::Type::Other;
					error.error.handledByPlatform = true;
					error.error.prismCode = QStringLiteral("Twitch.Error.NoChannel");
					error.error.message = QStringLiteral("No Twitch channel was found.");
					error.error.operation = QStringLiteral("channels");
					failed(error);
				}
				return;
			}
			if (ok)
				ok(pls::PlatformLoginResult{state.token, state.channels});
		},
		[weakSelf = weak_from_this(), parentGuard, failed = failure](const TwitchApiError &error) mutable {
			auto platform = weakSelf.lock();
			if (!platform)
				return;
			platform->showApiError(resolvedParent(parentGuard), error);
			if (failed)
				failed(makeLoginError(error, true));
		});
}

void TwitchPlatform::requestChannelsWithToken(const TokenState &token, quint64 generation, std::function<void(const pls::PlatformState &)> &&ok, std::function<void(const TwitchApiError &)> &&failed)
{
	const auto weakSelf = weak_from_this();
	const auto failure = failed;
	m_api->requestUser(
		token.tokenType, token.accessToken,
		[weakSelf, token, generation, ok = std::move(ok), failed = failure](const QJsonObject &response) mutable {
			auto platform = weakSelf.lock();
			if (!platform || generation != platform->m_requestGeneration)
				return;
			const auto users = response.value(QStringLiteral("data")).toArray();
			if (users.isEmpty()) {
				if (ok)
					ok(pls::PlatformState{token.toJson(), {}});
				return;
			}

			const QJsonObject user = users.first().toObject();
			const QString broadcasterId = user.value(QStringLiteral("id")).toString();
			const auto channelFailure = failed;
			platform->m_api->requestChannelInfo(
				token.tokenType, token.accessToken, broadcasterId,
				[weakSelf, token, generation, user, ok = std::move(ok), failed = channelFailure](const QJsonObject &channelResponse) mutable {
					auto current = weakSelf.lock();
					if (!current || generation != current->m_requestGeneration)
						return;
					const auto channels = channelResponse.value(QStringLiteral("data")).toArray();
					if (channels.isEmpty()) {
						if (ok)
							ok(pls::PlatformState{token.toJson(), {}});
						return;
					}
					const QJsonObject channel = channels.first().toObject();
					const auto parsed = parseChannel(user, channel);
					if (!parsed) {
						TwitchApiError error;
						error.operation = QStringLiteral("channels");
						error.message = QStringLiteral("Twitch channel response did not contain a valid broadcaster.");
						error.prismCode = QStringLiteral("Twitch.Error.InvalidResponse");
						if (failed)
							failed(error);
						return;
					}
					if (ok)
						ok(pls::PlatformState{token.toJson(), {*parsed}});
				},
				channelFailure);
		},
		failure);
}

void TwitchPlatform::requestCredentialChannels(const TokenState &token, quint64 generation, bool allowRefresh, std::function<void(const pls::PlatformState &)> ok,
					       std::function<void(const TwitchApiError &)> failed)
{
	if (token.validUntilMs > 0 && !token.isValid()) {
		if (allowRefresh && !token.refreshToken.isEmpty()) {
			refreshCredentialToken(token, generation, std::move(ok), std::move(failed));
			return;
		}
		TwitchApiError error;
		error.httpStatus = 401;
		error.operation = QStringLiteral("credential_login");
		error.message = QStringLiteral("The PRISM Twitch credential has expired.");
		error.prismCode = QStringLiteral("Twitch.Error.TokenExpired");
		if (failed)
			failed(error);
		return;
	}

	const auto weakSelf = weak_from_this();
	const auto requestOk = ok;
	requestChannelsWithToken(
		token, generation,
		[requestOk](const pls::PlatformState &state) {
			if (requestOk)
				requestOk(state);
		},
		[weakSelf, token, generation, allowRefresh, ok, failed = std::move(failed)](const TwitchApiError &error) mutable {
			auto platform = weakSelf.lock();
			if (!platform || generation != platform->m_requestGeneration)
				return;
			if (error.httpStatus == 401 && allowRefresh && !token.refreshToken.isEmpty()) {
				platform->refreshCredentialToken(token, generation, std::move(ok), std::move(failed));
				return;
			}
			if (failed)
				failed(error);
		});
}

void TwitchPlatform::refreshCredentialToken(const TokenState &token, quint64 generation, std::function<void(const pls::PlatformState &)> ok, std::function<void(const TwitchApiError &)> failed)
{
	if (token.refreshToken.isEmpty()) {
		TwitchApiError error;
		error.httpStatus = 401;
		error.operation = QStringLiteral("refresh_token");
		error.message = QStringLiteral("The PRISM Twitch refresh token is missing.");
		error.prismCode = QStringLiteral("Twitch.Error.TokenExpired");
		if (failed)
			failed(error);
		return;
	}

	const auto weakSelf = weak_from_this();
	const auto refreshFailure = failed;
	m_api->refreshToken(
		token.refreshToken,
		[weakSelf, token, generation, ok = std::move(ok), refreshFailure](const QJsonObject &response) mutable {
			auto platform = weakSelf.lock();
			if (!platform || generation != platform->m_requestGeneration)
				return;
			auto candidate = TokenState::fromJson(response, &token);
			if (!candidate) {
				TwitchApiError error;
				error.httpStatus = 401;
				error.operation = QStringLiteral("refresh_token");
				error.message = QStringLiteral("Invalid Twitch refresh token response.");
				error.prismCode = QStringLiteral("Twitch.Error.InvalidResponse");
				if (refreshFailure)
					refreshFailure(error);
				return;
			}
			platform->requestCredentialChannels(*candidate, generation, false, std::move(ok), std::move(refreshFailure));
		},
		[weakSelf, generation, failed = std::move(failed)](const TwitchApiError &error) {
			auto platform = weakSelf.lock();
			if (!platform || generation != platform->m_requestGeneration)
				return;
			if (failed)
				failed(error);
		});
}

void TwitchPlatform::logout()
{
	deactivateAppliedData();
	if (m_api)
		m_api->abortAllRequests();
	m_liveInfoByChannelId.clear();
	m_categoryCoverCache.clear();
}

pls::ILiveChannels TwitchPlatform::getChannels() const
{
	return m_channels;
}

pls::ILiveChannelPtr TwitchPlatform::getChannelById(const QString &channelId) const
{
	for (const auto &channel : m_channels) {
		if (channel && channel->id() == channelId)
			return channel;
	}
	return nullptr;
}

void TwitchPlatform::refreshChannels(std::function<void(const pls::ILiveChannels &channels)> &&ok, std::function<void(const pls::PlatformError &err)> &&failed)
{
	const quint64 generation = ++m_requestGeneration;
	const quint64 baseRevision = m_tokenRevision;
	const auto weakSelf = weak_from_this();
	const TokenState initialToken = m_token;

	std::function<void(const TwitchApiError &)> finalFailure = [weakSelf, generation, failed = std::move(failed)](const TwitchApiError &error) mutable {
		auto platform = weakSelf.lock();
		if (!platform || generation != platform->m_requestGeneration)
			return;
		for (auto &channel : platform->m_channelData)
			channel.raw.insert(QStringLiteral("title"), QString());
		for (auto &liveInfo : platform->m_liveInfoByChannelId)
			liveInfo.liveInfo.title.clear();
		for (const auto &channel : platform->m_channels) {
			auto twitchChannel = std::dynamic_pointer_cast<TwitchChannel>(channel);
			if (!twitchChannel)
				continue;
			for (const auto &dataChannel : platform->m_channelData) {
				if (dataChannel.id == twitchChannel->id()) {
					twitchChannel->updateBasicData(dataChannel);
					break;
				}
			}
		}
		if (failed)
			failed(makePlatformError(error, false));
	};

	std::function<void(const pls::PlatformState &)> complete = [weakSelf, generation, baseRevision, ok = std::move(ok), finalFailure](const pls::PlatformState &incomingState) mutable {
		auto platform = weakSelf.lock();
		if (!platform || generation != platform->m_requestGeneration)
			return;
		pls::PlatformState state = incomingState;
		if (state.channels.isEmpty()) {
			if (ok)
				ok({});
			return;
		}
		if (platform->m_tokenRevision != baseRevision && !platform->m_token.accessToken.isEmpty())
			state.token = platform->m_token.toJson();
		if (!platform->commitState(state)) {
			TwitchApiError error;
			error.operation = QStringLiteral("apply");
			error.message = QStringLiteral("Twitch state validation failed.");
			error.prismCode = QStringLiteral("Twitch.Error.InvalidResponse");
			if (finalFailure)
				finalFailure(error);
			return;
		}
		if (ok)
			ok(platform->m_channels);
	};

	const auto requestWithCurrentToken = [weakSelf, generation, complete, finalFailure]() {
		if (auto platform = weakSelf.lock(); platform && generation == platform->m_requestGeneration)
			platform->requestCredentialChannels(platform->m_token, generation, false, complete, finalFailure);
	};
	const auto refreshAndRetry = [weakSelf, generation, requestWithCurrentToken, finalFailure]() {
		if (auto platform = weakSelf.lock(); platform && generation == platform->m_requestGeneration)
			platform->refreshAccessToken(RequestScope::Channels, generation, requestWithCurrentToken, finalFailure);
	};

	if (initialToken.validUntilMs > 0 && !initialToken.isValid()) {
		refreshAndRetry();
		return;
	}

	requestCredentialChannels(initialToken, generation, false, std::move(complete),
				  [weakSelf, generation, baseRevision, refreshAndRetry, requestWithCurrentToken, finalFailure](const TwitchApiError &error) mutable {
					  auto platform = weakSelf.lock();
					  if (!platform || generation != platform->m_requestGeneration)
						  return;
					  if (platform->m_tokenRevision != baseRevision && platform->m_token.isValid()) {
						  requestWithCurrentToken();
						  return;
					  }
					  if (error.httpStatus == 401 && !platform->m_token.refreshToken.isEmpty()) {
						  refreshAndRetry();
						  return;
					  }
					  if (finalFailure)
						  finalFailure(error);
				  });
}

bool TwitchPlatform::apply(const pls::PlatformState &data)
{
	if (!twitch::configured())
		return false;
	if (data.token.isEmpty() && data.channels.isEmpty()) {
		deactivateAppliedData();
		return true;
	}
	const auto token = TokenState::fromJson(data.token);
	if (!token || data.channels.isEmpty())
		return false;
	return commitState(data);
}

bool TwitchPlatform::commitState(const pls::PlatformState &data)
{
	const auto token = TokenState::fromJson(data.token);
	if (!token || data.channels.isEmpty())
		return false;

	QHash<QString, std::shared_ptr<TwitchChannel>> existing;
	for (const auto &channel : m_channels) {
		if (auto twitch = std::dynamic_pointer_cast<TwitchChannel>(channel))
			existing.insert(twitch->id(), twitch);
	}

	QSet<QString> ids;
	QList<pls::PlatformChannelData> nextData;
	for (const auto &dataChannel : data.channels) {
		if (dataChannel.id.isEmpty() || dataChannel.name.isEmpty() || ids.contains(dataChannel.id))
			return false;
		ids.insert(dataChannel.id);
		nextData.append(dataChannel);
	}

	cancelPrepareLiveRequests(true);

	QSet<QString> currentIds;
	for (const auto &current : std::as_const(m_channelData))
		currentIds.insert(current.id);
	const bool sameIdentity = m_loggedIn && currentIds == ids;
	if (!sameIdentity)
	if (m_loggedIn && !sameIdentity) {
		cancelLiveInfoRequests(false);
		invalidateLiveInfoSession();
		resetTokenRefresh();
	}
	TokenState committedToken = *token;

	pls::ILiveChannels nextChannels;
	for (const auto &dataChannel : std::as_const(nextData)) {
		if (const auto old = existing.value(dataChannel.id)) {
			old->updateBasicData(dataChannel);
			nextChannels.append(old);
		} else {
			nextChannels.append(std::make_shared<TwitchChannel>(weak_from_this(), dataChannel));
		}
	}

	// All validation and object construction completed. The following swaps are the formal commit.
	++m_requestGeneration;
	if (m_token.accessToken != committedToken.accessToken || m_token.refreshToken != committedToken.refreshToken)
		++m_tokenRevision;
	m_token = committedToken;
	m_channelData = std::move(nextData);
	m_channels = std::move(nextChannels);
	for (auto it = m_liveInfoByChannelId.begin(); it != m_liveInfoByChannelId.end();) {
		if (ids.contains(it.key()))
			++it;
		else
			it = m_liveInfoByChannelId.erase(it);
	}
	m_loggedIn = true;
	startChatForCurrentChannel();
	return true;
}

pls::PlatformState TwitchPlatform::save() const
{
	pls::PlatformState state;
	state.token = m_token.toJson();
	state.channels = m_channelData;
	return state;
}

pls::DashboardActivationPolicy TwitchPlatform::dashboardChannelActivePolicy(const pls::ILiveChannelPtr &) const
{
	return {};
}

void TwitchPlatform::resetTemporaryDataForChannelRefresh() {}

void TwitchPlatform::prepareFrontendExit()
{
	if (m_chat)
		m_chat->remove();
}

void TwitchPlatform::deactivateAppliedData()
{
	cancelPrepareLiveRequests(true);
	cancelLiveInfoRequests(false);
	if (m_destroying) {
		m_liveInfoSessionInvalidated = {};
		m_liveInfoSessionId = 0;
	} else {
		invalidateLiveInfoSession();
	}
	resetTokenRefresh();
	++m_requestGeneration;
	++m_tokenRevision;
	if (m_chat)
		m_chat->remove();
	m_token = {};
	m_channelData.clear();
	m_channels.clear();
	m_liveInfoByChannelId.clear();
	m_categoryCoverCache.clear();
	m_loggedIn = false;
}

QString TwitchPlatform::channelLogin(const QString &channelId) const
{
	for (const auto &channel : m_channelData) {
		if (channel.id == channelId)
			return channel.raw.value(QStringLiteral("login")).toString();
	}
	return {};
}

void TwitchPlatform::prepareChannelLive(const QString &channelId, TwitchPrepareLiveCallback ok, TwitchErrorCallback failed)
{
	const auto weakSelf = weak_from_this();
	auto start = [weakSelf, channelId, ok = std::move(ok), failed = std::move(failed)] {
		if (auto platform = weakSelf.lock()) {
			platform->beginPrepareChannelLive(channelId, ok, failed);
			return;
		}
		if (failed) {
			auto error = localApiError(QStringLiteral("prepare_live"), QStringLiteral("Twitch.Error.SessionChanged"),
						   QStringLiteral("The Twitch platform was destroyed while preparing the broadcast."));
			error.networkError = QNetworkReply::OperationCanceledError;
			error.aborted = true;
			failed(error);
		}
	};
	pls_async_call_mt(start);
}

void TwitchPlatform::beginPrepareChannelLive(const QString &channelId, TwitchPrepareLiveCallback ok, TwitchErrorCallback failed)
{
	cancelPrepareLiveRequests(true);
	const quint64 generation = m_prepareLiveGate.begin();
	m_prepareAlertGeneration = generation;
	m_activePrepareLiveCompletion = std::make_shared<PrepareLiveCompletion>(PrepareLiveCompletion{generation, std::move(ok), std::move(failed), false});

	if (!m_loggedIn || channelId.trimmed().isEmpty() || !getChannelById(channelId) || m_token.accessToken.isEmpty()) {
		finishPrepareLiveFailure(generation, localApiError(QStringLiteral("prepare_live"), QStringLiteral("Twitch.Error.InvalidCredential"),
								   QStringLiteral("The Twitch channel credential is unavailable."), 401));
		return;
	}

	const auto weakSelf = weak_from_this();
	if (!m_token.refreshToken.isEmpty()) {
		refreshAccessToken(
			RequestScope::PrepareLive, generation,
			[weakSelf, channelId, generation]() {
				if (auto platform = weakSelf.lock())
					platform->validatePrepareLiveToken(channelId, generation);
			},
			[weakSelf, generation](const TwitchApiError &error) {
				if (auto platform = weakSelf.lock())
					platform->finishPrepareLiveFailure(generation, error);
			});
		return;
	}

	validatePrepareLiveToken(channelId, generation);
}

void TwitchPlatform::validatePrepareLiveToken(const QString &channelId, quint64 generation)
{
	if (!isScopeCurrent(RequestScope::PrepareLive, generation))
		return;
	if (m_token.accessToken.isEmpty()) {
		finishPrepareLiveFailure(generation,
					 localApiError(QStringLiteral("validate_token"), QStringLiteral("Twitch.Error.TokenExpired"), QStringLiteral("The Twitch access token is unavailable."), 401));
		return;
	}

	const auto weakSelf = weak_from_this();
	auto requestId = std::make_shared<TwitchApi::RequestId>(TwitchApi::InvalidRequestId);
	*requestId = m_api->validateToken(
		m_token.accessToken,
		[weakSelf, channelId, generation, requestId](const QJsonObject &validation) {
			auto platform = weakSelf.lock();
			if (!platform)
				return;
			platform->untrackRequest(RequestScope::PrepareLive, *requestId);
			if (!platform->isScopeCurrent(RequestScope::PrepareLive, generation))
				return;

			if (validation.value(QStringLiteral("client_id")).toString() != TWITCH_CLIENT_ID || validation.value(QStringLiteral("user_id")).toString() != channelId) {
				platform->finishPrepareLiveFailure(generation, localApiError(QStringLiteral("validate_token"), QStringLiteral("Twitch.Error.InvalidCredential"),
											     QStringLiteral("The Twitch token does not belong to this channel."), 401));
				return;
			}
			if (!hasScope(validation, QStringLiteral("channel:manage:broadcast"))) {
				platform->finishPrepareLiveFailure(generation, localApiError(QStringLiteral("validate_token"), QStringLiteral("Twitch.Error.Reauthorize"),
											     QStringLiteral("Twitch authorization must be renewed to manage broadcast."), 401));
				return;
			}

			const qint64 expiresIn = validation.value(QStringLiteral("expires_in")).toVariant().toLongLong();
			if (expiresIn > 0) {
				platform->m_token.expiresIn = expiresIn;
				platform->m_token.createTimeMs = QDateTime::currentMSecsSinceEpoch();
				platform->m_token.validUntilMs = platform->m_token.createTimeMs + qMax<qint64>(0, expiresIn - 180) * 1000;
			}
			platform->requestPrepareLiveStreamKey(channelId, generation);
		},
		[weakSelf, generation, requestId](const TwitchApiError &error) {
			if (auto platform = weakSelf.lock()) {
				platform->untrackRequest(RequestScope::PrepareLive, *requestId);
				platform->finishPrepareLiveFailure(generation, error);
			}
		});
	trackRequest(RequestScope::PrepareLive, *requestId);
}

void TwitchPlatform::requestPrepareLiveStreamKey(const QString &channelId, quint64 generation)
{
	if (!isScopeCurrent(RequestScope::PrepareLive, generation))
		return;

	const auto weakSelf = weak_from_this();
	auto requestId = std::make_shared<TwitchApi::RequestId>(TwitchApi::InvalidRequestId);
	*requestId = m_api->requestStreamKey(
		m_token.tokenType, m_token.accessToken, channelId,
		[weakSelf, channelId, generation, requestId](const QJsonObject &response) {
			auto platform = weakSelf.lock();
			if (!platform)
				return;
			platform->untrackRequest(RequestScope::PrepareLive, *requestId);
			if (!platform->isScopeCurrent(RequestScope::PrepareLive, generation))
				return;

			const QString streamKey = twitch_prepare_live::streamKey(response);
			if (streamKey.isEmpty()) {
				platform->finishPrepareLiveFailure(generation, localApiError(QStringLiteral("get_stream_key"), QStringLiteral("Twitch.Error.InvalidResponse"),
											     QStringLiteral("Twitch returned an empty stream key.")));
				return;
			}
			platform->requestPrepareLiveIngestServer(channelId, generation, streamKey);
		},
		[weakSelf, generation, requestId](const TwitchApiError &error) {
			if (auto platform = weakSelf.lock()) {
				platform->untrackRequest(RequestScope::PrepareLive, *requestId);
				platform->finishPrepareLiveFailure(generation, error);
			}
		});
	trackRequest(RequestScope::PrepareLive, *requestId);
}

void TwitchPlatform::requestPrepareLiveIngestServer(const QString &channelId, quint64 generation, const QString &streamKey)
{
	if (!isScopeCurrent(RequestScope::PrepareLive, generation))
		return;

	const auto weakSelf = weak_from_this();
	const auto useObsFallback = [weakSelf, channelId, generation, streamKey]() {
		auto platform = weakSelf.lock();
		if (!platform || !platform->isScopeCurrent(RequestScope::PrepareLive, generation))
			return;
		const QString streamServer = firstObsTwitchServer();
		if (streamServer.isEmpty()) {
			platform->finishPrepareLiveFailure(generation, localApiError(QStringLiteral("prepare_live_server"), QStringLiteral("Twitch.Error.StreamServerUnavailable"),
										     QStringLiteral("No Twitch ingest server is available from the Twitch API or OBS.")));
			return;
		}
		platform->requestPrepareLiveMetadata(channelId, generation, streamServer, streamKey);
	};

	if (!pls::platform_url::isHttps(QUrl(g_plsTwitchIngestServersUrl, QUrl::StrictMode))) {
		useObsFallback();
		return;
	}

	auto requestId = std::make_shared<TwitchApi::RequestId>(TwitchApi::InvalidRequestId);
	*requestId = m_api->requestIngestServers(
		[weakSelf, channelId, generation, streamKey, useObsFallback, requestId](const QJsonObject &response) {
			auto platform = weakSelf.lock();
			if (!platform)
				return;
			platform->untrackRequest(RequestScope::PrepareLive, *requestId);
			if (!platform->isScopeCurrent(RequestScope::PrepareLive, generation))
				return;

			const QString streamServer = twitch_prepare_live::ingestStreamServer(response);
			if (streamServer.isEmpty()) {
				useObsFallback();
				return;
			}
			platform->requestPrepareLiveMetadata(channelId, generation, streamServer, streamKey);
		},
		[weakSelf, generation, useObsFallback, requestId](const TwitchApiError &) {
			if (auto platform = weakSelf.lock()) {
				platform->untrackRequest(RequestScope::PrepareLive, *requestId);
				if (platform->isScopeCurrent(RequestScope::PrepareLive, generation))
					useObsFallback();
			}
		});
	trackRequest(RequestScope::PrepareLive, *requestId);
}

void TwitchPlatform::requestPrepareLiveMetadata(const QString &channelId, quint64 generation, const QString &streamServer, const QString &streamKey)
{
	if (!isScopeCurrent(RequestScope::PrepareLive, generation))
		return;

	const auto weakSelf = weak_from_this();
	auto requestId = std::make_shared<TwitchApi::RequestId>(TwitchApi::InvalidRequestId);
	*requestId = m_api->requestChannelInfo(
		m_token.tokenType, m_token.accessToken, channelId,
		[weakSelf, channelId, generation, streamServer, streamKey, requestId](const QJsonObject &response) {
			auto platform = weakSelf.lock();
			if (!platform)
				return;
			platform->untrackRequest(RequestScope::PrepareLive, *requestId);
			if (!platform->isScopeCurrent(RequestScope::PrepareLive, generation))
				return;

			const QJsonArray data = response.value(QStringLiteral("data")).toArray();
			if (data.isEmpty()) {
				platform->finishPrepareLiveFailure(generation, localApiError(QStringLiteral("get_channel"), QStringLiteral("Twitch.Error.InvalidResponse"),
											     QStringLiteral("Twitch returned no channel metadata.")));
				return;
			}

			const QJsonObject channelObject = data.first().toObject();
			TwitchLiveInfoState liveInfo;
			liveInfo.title = channelObject.value(QStringLiteral("title")).toString();
			if (liveInfo.title.trimmed().isEmpty()) {
				platform->setLiveInfoError(channelId, true);
				platform->finishPrepareLiveFailure(generation, localApiError(QStringLiteral("get_channel"), QStringLiteral("Twitch.LiveInfo.TitleRequired"),
											     QStringLiteral("A Twitch stream title is required."), 400));
				return;
			}
			liveInfo.category.id = channelObject.value(QStringLiteral("game_id")).toString();
			liveInfo.category.name = channelObject.value(QStringLiteral("game_name")).toString();
			liveInfo.broadcasterLanguage = channelObject.value(QStringLiteral("broadcaster_language")).toString();
			for (const auto &tag : channelObject.value(QStringLiteral("tags")).toArray()) {
				if (tag.isString())
					liveInfo.tags.append(tag.toString());
			}
			liveInfo.contentClassificationLabelIds = parseSelectedContentClassificationLabels(channelObject.value(QStringLiteral("content_classification_labels")).toArray());
			liveInfo.brandedContent = channelObject.value(QStringLiteral("is_branded_content")).toBool();
			platform->updateLiveInfoCache(channelId, liveInfo);
			platform->finishPrepareLiveSuccess(generation, TwitchPreparedLiveData{streamServer, streamKey, liveInfo.title});
		},
		[weakSelf, generation, requestId](const TwitchApiError &error) {
			if (auto platform = weakSelf.lock()) {
				platform->untrackRequest(RequestScope::PrepareLive, *requestId);
				platform->finishPrepareLiveFailure(generation, error);
			}
		});
	trackRequest(RequestScope::PrepareLive, *requestId);
}

void TwitchPlatform::finishPrepareLiveSuccess(quint64 generation, const TwitchPreparedLiveData &data)
{
	const auto completion = m_activePrepareLiveCompletion;
	if (!completion || completion->generation != generation || completion->completed || !m_prepareLiveGate.tryComplete(generation)) {
		return;
	}
	completion->completed = true;
	m_activePrepareLiveCompletion.reset();
	m_prepareLiveRequestIds.clear();
	if (completion->ok)
		completion->ok(data);
}

void TwitchPlatform::finishPrepareLiveFailure(quint64 generation, const TwitchApiError &error)
{
	const auto completion = m_activePrepareLiveCompletion;
	if (!completion || completion->generation != generation || completion->completed || !m_prepareLiveGate.tryComplete(generation)) {
		return;
	}
	completion->completed = true;
	m_activePrepareLiveCompletion.reset();
	abortScopeRequests(RequestScope::PrepareLive);
	if (completion->failed)
		completion->failed(error);
	if (error.aborted)
		return;
	const auto weakSelf = weak_from_this();
	pls_async_call_mt(m_api.get(), [weakSelf, generation, error] {
		auto platform = weakSelf.lock();
		if (!platform || platform->m_prepareAlertGeneration != generation)
			return;
		pls_check_app_exiting();
		if (isTwitchTokenExpiredError(error)) {
			if (const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard))
				dashboard->handlePlatformTokenExpired(pls::PlatformId::Twitch, pls::TokenExpiredSource::ClickGoLive, mainWindow());
			return;
		}
		platform->showApiError(mainWindow(), error);
	});
}

void TwitchPlatform::cancelPrepareLiveRequests(bool notifyConsumer)
{
	const auto completion = std::exchange(m_activePrepareLiveCompletion, {});
	m_prepareLiveGate.invalidate();
	m_prepareAlertGeneration = 0;
	abortScopeRequests(RequestScope::PrepareLive);
	if (!notifyConsumer || !completion || completion->completed || !completion->failed)
		return;

	completion->completed = true;
	TwitchApiError error =
		localApiError(QStringLiteral("prepare_live"), QStringLiteral("Twitch.Error.SessionChanged"), QStringLiteral("The Twitch channel session changed while preparing the broadcast."));
	error.networkError = QNetworkReply::OperationCanceledError;
	error.aborted = true;

	const auto failed = completion->failed;
	pls_async_call_mt([failed, error]() {
		if (failed)
			failed(error);
	});
}

bool TwitchPlatform::isScopeCurrent(RequestScope scope, quint64 generation) const
{
	switch (scope) {
	case RequestScope::Channels:
		return generation == m_requestGeneration;
	case RequestScope::LiveInfo:
		return generation == m_liveInfoGeneration;
	case RequestScope::CategorySearch:
		return generation == m_categorySearchGeneration;
	case RequestScope::CategoryCover:
		return generation == m_categoryCoverGeneration;
	case RequestScope::PrepareLive:
		return m_prepareLiveGate.isCurrent(generation);
	}
	return false;
}

void TwitchPlatform::trackRequest(RequestScope scope, TwitchApi::RequestId requestId)
{
	if (requestId == TwitchApi::InvalidRequestId)
		return;
	switch (scope) {
	case RequestScope::Channels:
		break;
	case RequestScope::LiveInfo:
		m_liveInfoRequestIds.insert(requestId);
		break;
	case RequestScope::CategorySearch:
		m_categorySearchRequestIds.insert(requestId);
		break;
	case RequestScope::CategoryCover:
		m_categoryCoverRequestIds.insert(requestId);
		break;
	case RequestScope::PrepareLive:
		m_prepareLiveRequestIds.insert(requestId);
		break;
	}
}

void TwitchPlatform::untrackRequest(RequestScope scope, TwitchApi::RequestId requestId)
{
	switch (scope) {
	case RequestScope::Channels:
		break;
	case RequestScope::LiveInfo:
		m_liveInfoRequestIds.remove(requestId);
		break;
	case RequestScope::CategorySearch:
		m_categorySearchRequestIds.remove(requestId);
		break;
	case RequestScope::CategoryCover:
		m_categoryCoverRequestIds.remove(requestId);
		break;
	case RequestScope::PrepareLive:
		m_prepareLiveRequestIds.remove(requestId);
		break;
	}
}

void TwitchPlatform::abortScopeRequests(RequestScope scope)
{
	QSet<TwitchApi::RequestId> *requestIds = nullptr;
	switch (scope) {
	case RequestScope::Channels:
		break;
	case RequestScope::LiveInfo:
		requestIds = &m_liveInfoRequestIds;
		break;
	case RequestScope::CategorySearch:
		requestIds = &m_categorySearchRequestIds;
		break;
	case RequestScope::CategoryCover:
		requestIds = &m_categoryCoverRequestIds;
		break;
	case RequestScope::PrepareLive:
		requestIds = &m_prepareLiveRequestIds;
		break;
	}
	if (!requestIds || requestIds->isEmpty())
		return;
	const auto ids = requestIds->values();
	requestIds->clear();
	m_api->abortRequests(ids);
}

quint64 TwitchPlatform::registerLiveInfoSession(TwitchErrorCallback invalidated)
{
	if (m_liveInfoSessionId != 0) {
		cancelLiveInfoRequests(false);
		invalidateLiveInfoSession();
	}
	do {
		++m_nextLiveInfoSessionId;
	} while (m_nextLiveInfoSessionId == 0);
	m_liveInfoSessionId = m_nextLiveInfoSessionId;
	m_liveInfoSessionInvalidated = std::move(invalidated);
	return m_liveInfoSessionId;
}

void TwitchPlatform::closeLiveInfoSession(quint64 sessionId)
{
	if (sessionId == 0 || sessionId != m_liveInfoSessionId)
		return;
	m_liveInfoSessionInvalidated = {};
	m_liveInfoSessionId = 0;
	cancelLiveInfoRequests(false);
}

void TwitchPlatform::invalidateLiveInfoSession()
{
	auto invalidated = std::exchange(m_liveInfoSessionInvalidated, {});
	m_liveInfoSessionId = 0;
	if (!invalidated)
		return;

	TwitchApiError error;
	error.networkError = QNetworkReply::OperationCanceledError;
	error.aborted = true;
	error.operation = QStringLiteral("live_info_session");
	error.message = QStringLiteral("The Twitch channel session changed while live information was open.");
	error.prismCode = QStringLiteral("Twitch.Error.SessionChanged");
	if (m_api)
		pls_async_call(m_api.get(), [invalidated = std::move(invalidated), error] { invalidated(error); });
}

void TwitchPlatform::cancelCategorySearch()
{
	++m_categorySearchGeneration;
	++m_categoryCoverGeneration;
	abortScopeRequests(RequestScope::CategorySearch);
	abortScopeRequests(RequestScope::CategoryCover);
}

void TwitchPlatform::cancelLiveInfoRequests(bool notifyConsumer)
{
	auto consumer = notifyConsumer ? m_activeLiveInfoFailure : nullptr;
	m_activeLiveInfoFailure.reset();
	m_activeLiveInfoGeneration = 0;
	++m_liveInfoGeneration;
	abortScopeRequests(RequestScope::LiveInfo);
	cancelCategorySearch();
	if (consumer && *consumer) {
		TwitchApiError error;
		error.networkError = QNetworkReply::OperationCanceledError;
		error.aborted = true;
		error.operation = QStringLiteral("live_info_session");
		error.message = QStringLiteral("The Twitch channel session changed while live information was open.");
		error.prismCode = QStringLiteral("Twitch.Error.SessionChanged");
		if (m_api) {
			pls_async_call(m_api.get(), [consumer, error]() {
				if (*consumer)
					(*consumer)(error);
			});
		}
	}
}

void TwitchPlatform::refreshAccessToken(RequestScope scope, quint64 generation, std::function<void()> ok, TwitchErrorCallback failed)
{
	if (!isScopeCurrent(scope, generation))
		return;
	for (int index = m_tokenRefreshWaiters.size() - 1; index >= 0; --index) {
		const auto &waiter = m_tokenRefreshWaiters.at(index);
		if (!isScopeCurrent(waiter.scope, waiter.generation))
			m_tokenRefreshWaiters.removeAt(index);
	}
	m_tokenRefreshWaiters.append({scope, generation, std::move(ok), std::move(failed)});
	if (m_tokenRefreshInFlight)
		return;
	if (m_token.refreshToken.isEmpty()) {
		drainTokenRefreshWaiters(localApiError(QStringLiteral("refresh_token"), QStringLiteral("Twitch.Error.Reauthorize"), QStringLiteral("The Twitch refresh token is missing."), 401));
		return;
	}

	m_tokenRefreshInFlight = true;
	requestTokenRefresh(m_token, m_tokenRevision);
}

void TwitchPlatform::requestTokenRefresh(const TokenState &baseToken, quint64 baseRevision)
{
	if (m_tokenRevision != baseRevision || m_token.accessToken != baseToken.accessToken || m_token.refreshToken != baseToken.refreshToken) {
		finishTokenRefreshFailure(baseRevision,
					  localApiError(QStringLiteral("refresh_token"), QStringLiteral("Twitch.Error.SessionChanged"),
							QStringLiteral("The Twitch channel session changed during token refresh."), 401));
		return;
	}
	const auto weakSelf = weak_from_this();
	m_tokenRefreshRequestId = m_api->refreshToken(
		baseToken.refreshToken,
		[weakSelf, baseToken, baseRevision](const QJsonObject &response) {
			if (auto platform = weakSelf.lock())
				platform->finishTokenRefreshSuccess(baseToken, baseRevision, response);
		},
		[weakSelf, baseRevision](const TwitchApiError &error) {
			if (auto platform = weakSelf.lock())
				platform->finishTokenRefreshFailure(baseRevision, error);
		});
}

void TwitchPlatform::finishTokenRefreshSuccess(const TokenState &baseToken, quint64 baseRevision, const QJsonObject &response)
{
	const auto candidate = TokenState::fromJson(response, &baseToken);
	if (!candidate) {
		finishTokenRefreshFailure(baseRevision,
					  localApiError(QStringLiteral("refresh_token"), QStringLiteral("Twitch.Error.InvalidResponse"), QStringLiteral("Invalid Twitch refresh token response."),
							401));
		return;
	}

	m_tokenRefreshInFlight = false;
	m_tokenRefreshRequestId = TwitchApi::InvalidRequestId;
	const bool sameBase = m_tokenRevision == baseRevision && m_token.accessToken == baseToken.accessToken && m_token.refreshToken == baseToken.refreshToken;
	if (sameBase) {
		m_token = *candidate;
		++m_tokenRevision;
		persistDashboardState();
		drainTokenRefreshWaiters(std::nullopt);
		return;
	}
	if (m_loggedIn && m_token.isValid()) {
		drainTokenRefreshWaiters(std::nullopt);
		return;
	}
	drainTokenRefreshWaiters(
		localApiError(QStringLiteral("refresh_token"), QStringLiteral("Twitch.Error.SessionChanged"), QStringLiteral("The Twitch channel session changed during token refresh."), 401));
}

void TwitchPlatform::finishTokenRefreshFailure(quint64 baseRevision, TwitchApiError error)
{
	m_tokenRefreshRequestId = TwitchApi::InvalidRequestId;
	if (m_tokenRevision != baseRevision && m_loggedIn && m_token.isValid()) {
		m_tokenRefreshInFlight = false;
		drainTokenRefreshWaiters(std::nullopt);
		return;
	}
	m_tokenRefreshInFlight = false;
	if (error.operation == QStringLiteral("refresh_token") && error.prismCode != QStringLiteral("Twitch.Error.InvalidResponse") && (error.httpStatus == 400 || error.httpStatus == 401)) {
		error.httpStatus = 401;
		error.prismCode = QStringLiteral("Twitch.Error.Reauthorize");
	}
	drainTokenRefreshWaiters(error);
}

void TwitchPlatform::drainTokenRefreshWaiters(const std::optional<TwitchApiError> &error)
{
	auto waiters = std::exchange(m_tokenRefreshWaiters, {});
	for (auto &waiter : waiters) {
		if (!isScopeCurrent(waiter.scope, waiter.generation))
			continue;
		if (error) {
			if (waiter.failed)
				waiter.failed(*error);
		} else if (waiter.ok) {
			waiter.ok();
		}
	}
}

void TwitchPlatform::resetTokenRefresh()
{
	if (m_tokenRefreshRequestId != TwitchApi::InvalidRequestId && m_api)
		m_api->abortRequest(m_tokenRefreshRequestId);
	m_tokenRefreshRequestId = TwitchApi::InvalidRequestId;
	m_tokenRefreshInFlight = false;
	m_tokenRefreshWaiters.clear();
}

void TwitchPlatform::persistDashboardState() const
{
	if (!m_loggedIn || m_channelData.isEmpty())
		return;
	if (const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard))
		dashboard->storePlatformState(id(), save());
}

void TwitchPlatform::loadLiveInfo(const QString &channelId, const QString &locale, TwitchLiveInfoCallback ok, TwitchErrorCallback failed)
{
	cancelLiveInfoRequests(true);
	const quint64 generation = m_liveInfoGeneration;
	const auto weakSelf = weak_from_this();
	auto success = std::make_shared<TwitchLiveInfoCallback>([weakSelf, generation, ok = std::move(ok)](const TwitchLiveInfoBundle &bundle) mutable {
		if (auto platform = weakSelf.lock(); platform && platform->m_activeLiveInfoGeneration == generation) {
			platform->m_activeLiveInfoFailure.reset();
			platform->m_activeLiveInfoGeneration = 0;
		}
		if (ok)
			ok(bundle);
	});
	auto failure = std::make_shared<TwitchErrorCallback>([weakSelf, channelId, generation, failed = std::move(failed)](const TwitchApiError &error) mutable {
		if (auto platform = weakSelf.lock()) {
			platform->setLiveInfoError(channelId, true);
			if (platform->m_activeLiveInfoGeneration == generation) {
				platform->m_activeLiveInfoFailure.reset();
				platform->m_activeLiveInfoGeneration = 0;
			}
		}
		if (failed)
			failed(error);
	});
	m_activeLiveInfoFailure = failure;
	m_activeLiveInfoGeneration = generation;
	if (channelId.trimmed().isEmpty() || m_token.accessToken.isEmpty()) {
		if (*failure)
			(*failure)(
				localApiError(QStringLiteral("get_live_info"), QStringLiteral("Twitch.Error.InvalidCredential"), QStringLiteral("The Twitch channel credential is unavailable."), 401));
		return;
	}
	loadLiveInfoImpl(channelId, locale, generation, true, success, failure);
}

void TwitchPlatform::loadLiveInfoImpl(const QString &channelId, const QString &locale, quint64 generation, bool allowRefresh, const std::shared_ptr<TwitchLiveInfoCallback> &ok,
				      const std::shared_ptr<TwitchErrorCallback> &failed)
{
	if (!isScopeCurrent(RequestScope::LiveInfo, generation))
		return;
	if (!m_token.isValid()) {
		if (!allowRefresh) {
			if (*failed)
				(*failed)(localApiError(QStringLiteral("get_live_info"), QStringLiteral("Twitch.Error.TokenExpired"), QStringLiteral("The Twitch access token has expired."), 401));
			return;
		}
		const auto weakSelf = weak_from_this();
		refreshAccessToken(
			RequestScope::LiveInfo, generation,
			[weakSelf, channelId, locale, generation, ok, failed]() {
				if (auto platform = weakSelf.lock())
					platform->loadLiveInfoImpl(channelId, locale, generation, false, ok, failed);
			},
			[failed](const TwitchApiError &error) {
				if (*failed)
					(*failed)(error);
			});
		return;
	}

	const auto weakSelf = weak_from_this();
	auto startLiveInfoRequests = [weakSelf, channelId, locale, generation, allowRefresh, ok, failed]() mutable {
		auto platform = weakSelf.lock();
		if (!platform || !platform->isScopeCurrent(RequestScope::LiveInfo, generation))
			return;

		struct LoadContext {
			TwitchLiveInfoBundle bundle;
			int pendingParts = 2;
			bool completed = false;
		};
		auto context = std::make_shared<LoadContext>();
		auto finishPart = [weakSelf, channelId, generation, context, ok]() {
			auto current = weakSelf.lock();
			if (!current || context->completed || !current->isScopeCurrent(RequestScope::LiveInfo, generation))
				return;
			if (--context->pendingParts != 0)
				return;
			context->completed = true;
			current->m_liveInfoByChannelId.insert(channelId, context->bundle);
			current->updateLiveInfoCache(channelId, context->bundle.liveInfo);
			if (*ok)
				(*ok)(context->bundle);
		};

		auto reportFailure = std::make_shared<TwitchErrorCallback>();
		*reportFailure = [weakSelf, channelId, locale, generation, allowRefresh, context, ok, failed](const TwitchApiError &error) {
			auto current = weakSelf.lock();
			if (!current || context->completed || !current->isScopeCurrent(RequestScope::LiveInfo, generation))
				return;
			context->completed = true;
			current->abortScopeRequests(RequestScope::LiveInfo);
			if (error.httpStatus == 401 && allowRefresh) {
				current->refreshAccessToken(
					RequestScope::LiveInfo, generation,
					[weakSelf, channelId, locale, generation, ok, failed]() {
						if (auto retryPlatform = weakSelf.lock())
							retryPlatform->loadLiveInfoImpl(channelId, locale, generation, false, ok, failed);
					},
					[weakSelf, channelId, failed](const TwitchApiError &refreshError) {
						if (auto retryPlatform = weakSelf.lock())
							retryPlatform->setLiveInfoError(channelId, true);
						if (*failed)
							(*failed)(refreshError);
					});
				return;
			}
			current->setLiveInfoError(channelId, true);
			if (*failed)
				(*failed)(error);
		};

		auto labelsRequestId = std::make_shared<TwitchApi::RequestId>(TwitchApi::InvalidRequestId);
		*labelsRequestId = platform->m_api->requestContentClassificationLabels(
			platform->m_token.tokenType, platform->m_token.accessToken, locale,
			[weakSelf, generation, context, finishPart, reportFailure, labelsRequestId](const QJsonObject &response) mutable {
				auto current = weakSelf.lock();
				if (!current)
					return;
				current->untrackRequest(RequestScope::LiveInfo, *labelsRequestId);
				if (context->completed || !current->isScopeCurrent(RequestScope::LiveInfo, generation))
					return;
				QSet<QString> returnedIds;
				for (const auto &value : response.value(QStringLiteral("data")).toArray()) {
					const auto object = value.toObject();
					const QString id = object.value(QStringLiteral("id")).toString();
					const QString name = object.value(QStringLiteral("name")).toString();
					const QString description = object.value(QStringLiteral("description")).toString();
					if (!isWritableContentClassificationLabel(id) || returnedIds.contains(id) || name.trimmed().isEmpty() || description.trimmed().isEmpty())
						continue;
					returnedIds.insert(id);
					context->bundle.contentClassificationLabels.append({id, name, description});
				}
				if (returnedIds.size() != writableContentClassificationLabelIds().size()) {
					(*reportFailure)(localApiError(QStringLiteral("get_ccl"), QStringLiteral("Twitch.Error.InvalidResponse"),
								       QStringLiteral("Twitch did not return the complete writable content classification catalog.")));
					return;
				}
				finishPart();
			},
			[weakSelf, generation, context, reportFailure, labelsRequestId](const TwitchApiError &error) mutable {
				if (auto current = weakSelf.lock()) {
					current->untrackRequest(RequestScope::LiveInfo, *labelsRequestId);
					if (!context->completed && current->isScopeCurrent(RequestScope::LiveInfo, generation) && *reportFailure)
						(*reportFailure)(error);
				}
			});
		platform->trackRequest(RequestScope::LiveInfo, *labelsRequestId);

		auto channelRequestId = std::make_shared<TwitchApi::RequestId>(TwitchApi::InvalidRequestId);
		*channelRequestId = platform->m_api->requestChannelInfo(
			platform->m_token.tokenType, platform->m_token.accessToken, channelId,
			[weakSelf, generation, context, finishPart, reportFailure, channelRequestId](const QJsonObject &response) mutable {
				auto current = weakSelf.lock();
				if (!current)
					return;
				current->untrackRequest(RequestScope::LiveInfo, *channelRequestId);
				if (context->completed || !current->isScopeCurrent(RequestScope::LiveInfo, generation))
					return;
				const auto data = response.value(QStringLiteral("data")).toArray();
				if (data.isEmpty()) {
					(*reportFailure)(localApiError(QStringLiteral("get_channel"), QStringLiteral("Twitch.Error.InvalidResponse"),
								       QStringLiteral("Twitch did not return channel information.")));
					return;
				}
				const auto channel = data.first().toObject();
				auto &liveInfo = context->bundle.liveInfo;
				liveInfo.title = channel.value(QStringLiteral("title")).toString();
				liveInfo.category.id = channel.value(QStringLiteral("game_id")).toString();
				liveInfo.category.name = channel.value(QStringLiteral("game_name")).toString();
				liveInfo.broadcasterLanguage = channel.value(QStringLiteral("broadcaster_language")).toString();
				for (const auto &tag : channel.value(QStringLiteral("tags")).toArray()) {
					if (tag.isString())
						liveInfo.tags.append(tag.toString());
				}
				liveInfo.contentClassificationLabelIds = parseSelectedContentClassificationLabels(channel.value(QStringLiteral("content_classification_labels")).toArray());
				liveInfo.brandedContent = channel.value(QStringLiteral("is_branded_content")).toBool();
				if (liveInfo.category.id.isEmpty()) {
					finishPart();
					return;
				}

				auto gameRequestId = std::make_shared<TwitchApi::RequestId>(TwitchApi::InvalidRequestId);
				*gameRequestId = current->m_api->requestGame(
					current->m_token.tokenType, current->m_token.accessToken, liveInfo.category.id,
					[weakSelf, generation, context, finishPart, reportFailure, gameRequestId](const QJsonObject &gameResponse) mutable {
						auto gamePlatform = weakSelf.lock();
						if (!gamePlatform)
							return;
						gamePlatform->untrackRequest(RequestScope::LiveInfo, *gameRequestId);
						if (context->completed || !gamePlatform->isScopeCurrent(RequestScope::LiveInfo, generation))
							return;
						const auto games = gameResponse.value(QStringLiteral("data")).toArray();
						if (games.isEmpty()) {
							finishPart();
							return;
						}
						const TwitchCategory category = parseCategory(games.first().toObject());
						if (!category.id.isEmpty())
							context->bundle.liveInfo.category.id = category.id;
						if (!category.name.isEmpty())
							context->bundle.liveInfo.category.name = category.name;
						context->bundle.liveInfo.category.boxArtUrl = category.boxArtUrl;
						finishPart();
					},
					[weakSelf, generation, context, finishPart, gameRequestId](const TwitchApiError &) mutable {
						if (auto gamePlatform = weakSelf.lock()) {
							gamePlatform->untrackRequest(RequestScope::LiveInfo, *gameRequestId);
							if (!context->completed && gamePlatform->isScopeCurrent(RequestScope::LiveInfo, generation))
								finishPart();
						}
					});
				current->trackRequest(RequestScope::LiveInfo, *gameRequestId);
			},
			[weakSelf, generation, context, reportFailure, channelRequestId](const TwitchApiError &error) mutable {
				if (auto current = weakSelf.lock()) {
					current->untrackRequest(RequestScope::LiveInfo, *channelRequestId);
					if (!context->completed && current->isScopeCurrent(RequestScope::LiveInfo, generation) && *reportFailure)
						(*reportFailure)(error);
				}
			});
		platform->trackRequest(RequestScope::LiveInfo, *channelRequestId);
	};
	startLiveInfoRequests();
}

void TwitchPlatform::searchCategories(const QString &query, int first, TwitchCategorySearchCallback ok, TwitchErrorCallback failed)
{
	cancelCategorySearch();
	const quint64 generation = m_categorySearchGeneration;
	auto success = std::make_shared<TwitchCategorySearchCallback>(std::move(ok));
	auto failure = std::make_shared<TwitchErrorCallback>(std::move(failed));
	const QString trimmedQuery = query.trimmed();
	if (m_token.accessToken.isEmpty()) {
		if (*failure)
			(*failure)(localApiError(trimmedQuery.isEmpty() ? QStringLiteral("get_top_games") : QStringLiteral("search_categories"), QStringLiteral("Twitch.Error.InvalidCredential"),
						 QStringLiteral("The Twitch channel credential is unavailable."), 401));
		return;
	}
	searchCategoriesImpl(trimmedQuery, qBound(1, first, 100), generation, true, success, failure);
}

void TwitchPlatform::searchCategoriesImpl(const QString &query, int first, quint64 generation, bool allowRefresh, const std::shared_ptr<TwitchCategorySearchCallback> &ok,
					  const std::shared_ptr<TwitchErrorCallback> &failed)
{
	if (!isScopeCurrent(RequestScope::CategorySearch, generation))
		return;
	if (!m_token.isValid()) {
		if (!allowRefresh) {
			if (*failed)
				(*failed)(localApiError(query.isEmpty() ? QStringLiteral("get_top_games") : QStringLiteral("search_categories"), QStringLiteral("Twitch.Error.TokenExpired"),
							QStringLiteral("The Twitch access token has expired."), 401));
			return;
		}
		const auto weakSelf = weak_from_this();
		refreshAccessToken(
			RequestScope::CategorySearch, generation,
			[weakSelf, query, first, generation, ok, failed]() {
				if (auto platform = weakSelf.lock())
					platform->searchCategoriesImpl(query, first, generation, false, ok, failed);
			},
			[failed](const TwitchApiError &error) {
				if (*failed)
					(*failed)(error);
			});
		return;
	}

	const auto weakSelf = weak_from_this();
	auto requestId = std::make_shared<TwitchApi::RequestId>(TwitchApi::InvalidRequestId);
	TwitchApi::JsonCallback handleSuccess = [weakSelf, generation, first, ok, requestId](const QJsonObject &response) mutable {
		auto platform = weakSelf.lock();
		if (!platform)
			return;
		platform->untrackRequest(RequestScope::CategorySearch, *requestId);
		if (!platform->isScopeCurrent(RequestScope::CategorySearch, generation))
			return;
		QList<TwitchCategory> categories;
		for (const auto &value : response.value(QStringLiteral("data")).toArray()) {
			const TwitchCategory category = parseCategory(value.toObject());
			if (category.id.isEmpty() || category.name.isEmpty())
				continue;
			categories.append(category);
			if (categories.size() >= first)
				break;
		}
		if (*ok)
			(*ok)(categories);
	};
	TwitchApi::ErrorCallback handleFailure = [weakSelf, query, first, generation, allowRefresh, ok, failed, requestId](const TwitchApiError &error) mutable {
		auto platform = weakSelf.lock();
		if (!platform)
			return;
		platform->untrackRequest(RequestScope::CategorySearch, *requestId);
		if (!platform->isScopeCurrent(RequestScope::CategorySearch, generation))
			return;
		if (error.httpStatus == 401 && allowRefresh) {
			platform->refreshAccessToken(
				RequestScope::CategorySearch, generation,
				[weakSelf, query, first, generation, ok, failed]() {
					if (auto retryPlatform = weakSelf.lock())
						retryPlatform->searchCategoriesImpl(query, first, generation, false, ok, failed);
				},
				[failed](const TwitchApiError &refreshError) {
					if (*failed)
						(*failed)(refreshError);
				});
			return;
		}
		if (*failed)
			(*failed)(error);
	};
	const int pageSize = qBound(1, first, 100);
	if (query.isEmpty()) {
		*requestId = m_api->requestTopGames(m_token.tokenType, m_token.accessToken, pageSize, std::move(handleSuccess), std::move(handleFailure));
	} else {
		*requestId = m_api->searchCategories(m_token.tokenType, m_token.accessToken, query, pageSize, std::move(handleSuccess), std::move(handleFailure));
	}
	trackRequest(RequestScope::CategorySearch, *requestId);
}

void TwitchPlatform::loadCategoryCover(const QString &boxArtUrl, const QSize &size, TwitchPixmapCallback ok, TwitchErrorCallback failed)
{
	const QString resolvedUrl = resolvedBoxArtUrl(boxArtUrl.trimmed(), size);
	const QUrl sourceUrl(resolvedUrl);
	const bool trustedHost = sourceUrl.host().compare(QStringLiteral("static-cdn.jtvnw.net"), Qt::CaseInsensitive) == 0;
	if (resolvedUrl.isEmpty() || size.width() <= 0 || size.height() <= 0 || size.width() > 512 || size.height() > 512 ||
	    sourceUrl.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) != 0 || !trustedHost) {
		if (failed)
			failed(localApiError(QStringLiteral("category_cover"), QStringLiteral("Twitch.Error.BadRequest"), QStringLiteral("The Twitch category cover URL is invalid.")));
		return;
	}
	const QString cacheKey = resolvedUrl + QStringLiteral("|%1x%2").arg(size.width()).arg(size.height());
	if (const auto *cached = m_categoryCoverCache.object(cacheKey)) {
		if (ok)
			ok(*cached);
		return;
	}

	const quint64 generation = m_categoryCoverGeneration;
	const auto weakSelf = weak_from_this();
	auto requestId = std::make_shared<TwitchApi::RequestId>(TwitchApi::InvalidRequestId);
	*requestId = m_api->requestData(
		resolvedUrl,
		[weakSelf, generation, cacheKey, size, ok = std::move(ok), failed, requestId](const QByteArray &data) mutable {
			auto platform = weakSelf.lock();
			if (!platform)
				return;
			platform->untrackRequest(RequestScope::CategoryCover, *requestId);
			if (!platform->isScopeCurrent(RequestScope::CategoryCover, generation))
				return;
			constexpr qsizetype maximumEncodedBytes = 2 * 1024 * 1024;
			if (data.size() > maximumEncodedBytes) {
				if (failed)
					failed(localApiError(QStringLiteral("category_cover"), QStringLiteral("Twitch.Error.InvalidResponse"),
							     QStringLiteral("The Twitch category cover is too large.")));
				return;
			}
			QBuffer buffer;
			buffer.setData(data);
			buffer.open(QIODevice::ReadOnly);
			QImageReader reader(&buffer);
			const QSize sourceSize = reader.size();
			constexpr qint64 maximumSourcePixels = 16LL * 1024 * 1024;
			if (!sourceSize.isValid() || sourceSize.width() > 4096 || sourceSize.height() > 4096 || static_cast<qint64>(sourceSize.width()) * sourceSize.height() > maximumSourcePixels) {
				if (failed)
					failed(localApiError(QStringLiteral("category_cover"), QStringLiteral("Twitch.Error.InvalidResponse"),
							     QStringLiteral("Twitch returned invalid category cover dimensions.")));
				return;
			}
			reader.setAutoTransform(true);
			QRect clipRect(QPoint(0, 0), sourceSize);
			if (static_cast<qint64>(sourceSize.width()) * size.height() > static_cast<qint64>(sourceSize.height()) * size.width()) {
				const int cropWidth = qMax(1, static_cast<int>(static_cast<qint64>(sourceSize.height()) * size.width() / size.height()));
				clipRect.setLeft((sourceSize.width() - cropWidth) / 2);
				clipRect.setWidth(cropWidth);
			} else {
				const int cropHeight = qMax(1, static_cast<int>(static_cast<qint64>(sourceSize.width()) * size.height() / size.width()));
				clipRect.setTop((sourceSize.height() - cropHeight) / 2);
				clipRect.setHeight(cropHeight);
			}
			reader.setClipRect(clipRect);
			reader.setScaledSize(size);
			QImage image = reader.read();
			if (image.isNull()) {
				if (failed)
					failed(localApiError(QStringLiteral("category_cover"), QStringLiteral("Twitch.Error.InvalidResponse"),
							     QStringLiteral("Twitch returned an invalid category cover.")));
				return;
			}
			if (image.size() != size)
				image = image.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
			const QPixmap pixmap = QPixmap::fromImage(image);
			if (pixmap.isNull()) {
				if (failed)
					failed(localApiError(QStringLiteral("category_cover"), QStringLiteral("Twitch.Error.InvalidResponse"),
							     QStringLiteral("Twitch returned an invalid category cover.")));
				return;
			}
			const int cacheCostKb = qMax(128, static_cast<int>((pixmap.width() * pixmap.height() * 4 + 1023) / 1024));
			platform->m_categoryCoverCache.insert(cacheKey, new QPixmap(pixmap), cacheCostKb);
			if (ok)
				ok(pixmap);
		},
		[weakSelf, generation, failed = std::move(failed), requestId](const TwitchApiError &error) mutable {
			if (auto platform = weakSelf.lock()) {
				platform->untrackRequest(RequestScope::CategoryCover, *requestId);
				if (platform->isScopeCurrent(RequestScope::CategoryCover, generation) && failed)
					failed(error);
			}
		},
		QStringLiteral("category_cover"));
	trackRequest(RequestScope::CategoryCover, *requestId);
}

void TwitchPlatform::saveLiveInfo(const QString &channelId, const TwitchLiveInfoState &liveInfo, TwitchOperationCallback ok, TwitchErrorCallback failed)
{
	cancelLiveInfoRequests(true);
	const quint64 generation = m_liveInfoGeneration;
	const auto weakSelf = weak_from_this();
	auto success = std::make_shared<TwitchOperationCallback>([weakSelf, generation, ok = std::move(ok)]() mutable {
		if (auto platform = weakSelf.lock(); platform && platform->m_activeLiveInfoGeneration == generation) {
			platform->m_activeLiveInfoFailure.reset();
			platform->m_activeLiveInfoGeneration = 0;
		}
		if (ok)
			ok();
	});
	auto failure = std::make_shared<TwitchErrorCallback>([weakSelf, channelId, generation, failed = std::move(failed)](const TwitchApiError &error) mutable {
		if (auto platform = weakSelf.lock()) {
			platform->setLiveInfoError(channelId, true);
			if (platform->m_activeLiveInfoGeneration == generation) {
				platform->m_activeLiveInfoFailure.reset();
				platform->m_activeLiveInfoGeneration = 0;
			}
		}
		if (failed)
			failed(error);
	});
	m_activeLiveInfoFailure = failure;
	m_activeLiveInfoGeneration = generation;
	auto invalid = [failure](const QString &message) {
		if (*failure)
			(*failure)(localApiError(QStringLiteral("modify_channel"), QStringLiteral("Twitch.Error.BadRequest"), message));
	};

	if (channelId.trimmed().isEmpty() || m_token.accessToken.isEmpty()) {
		invalid(QStringLiteral("The Twitch channel credential is unavailable."));
		return;
	}
	if (liveInfo.title.trimmed().isEmpty()) {
		invalid(QStringLiteral("A Twitch stream title is required."));
		return;
	}
	if (graphemeLength(liveInfo.title) > 140) {
		invalid(QStringLiteral("The Twitch stream title cannot exceed 140 characters."));
		return;
	}
	if (liveInfo.tags.size() > 10) {
		invalid(QStringLiteral("Twitch accepts at most 10 tags."));
		return;
	}
	for (const auto &tag : liveInfo.tags) {
		if (!isValidTag(tag)) {
			invalid(QStringLiteral("Each Twitch tag must contain at most 25 letters or numbers, without spaces or special characters."));
			return;
		}
	}
	const QString language = liveInfo.broadcasterLanguage.trimmed().toLower();
	static const QRegularExpression languageExpression(QStringLiteral("^[a-z]{2}$"));
	if (!language.isEmpty() && language != QStringLiteral("other") && !languageExpression.match(language).hasMatch()) {
		invalid(QStringLiteral("The Twitch stream language code is invalid."));
		return;
	}
	QSet<QString> selectedLabels;
	for (const auto &id : liveInfo.contentClassificationLabelIds) {
		if (!isWritableContentClassificationLabel(id)) {
			invalid(QStringLiteral("The Twitch content classification selection contains a read-only or unknown label."));
			return;
		}
		selectedLabels.insert(id);
	}

	TwitchLiveInfoState normalized = liveInfo;
	normalized.broadcasterLanguage = language;
	normalized.contentClassificationLabelIds.clear();
	for (const auto &id : writableContentClassificationLabelIds()) {
		if (selectedLabels.contains(id))
			normalized.contentClassificationLabelIds.append(id);
	}
	saveLiveInfoImpl(channelId, normalized, generation, true, success, failure);
}

void TwitchPlatform::saveLiveInfoImpl(const QString &channelId, const TwitchLiveInfoState &liveInfo, quint64 generation, bool allowRefresh, const std::shared_ptr<TwitchOperationCallback> &ok,
				      const std::shared_ptr<TwitchErrorCallback> &failed)
{
	if (!isScopeCurrent(RequestScope::LiveInfo, generation))
		return;
	if (!m_token.isValid()) {
		if (!allowRefresh) {
			if (*failed)
				(*failed)(localApiError(QStringLiteral("modify_channel"), QStringLiteral("Twitch.Error.TokenExpired"), QStringLiteral("The Twitch access token has expired."), 401));
			return;
		}
		const auto weakSelf = weak_from_this();
		refreshAccessToken(
			RequestScope::LiveInfo, generation,
			[weakSelf, channelId, liveInfo, generation, ok, failed]() {
				if (auto platform = weakSelf.lock())
					platform->saveLiveInfoImpl(channelId, liveInfo, generation, false, ok, failed);
			},
			[failed](const TwitchApiError &error) {
				if (*failed)
					(*failed)(error);
			});
		return;
	}

	const auto weakSelf = weak_from_this();
	auto validateRequestId = std::make_shared<TwitchApi::RequestId>(TwitchApi::InvalidRequestId);
	*validateRequestId = m_api->validateToken(
		m_token.accessToken,
		[weakSelf, channelId, liveInfo, generation, allowRefresh, ok, failed, validateRequestId](const QJsonObject &validation) mutable {
			auto platform = weakSelf.lock();
			if (!platform)
				return;
			platform->untrackRequest(RequestScope::LiveInfo, *validateRequestId);
			if (!platform->isScopeCurrent(RequestScope::LiveInfo, generation))
				return;
			if (validation.value(QStringLiteral("client_id")).toString() != TWITCH_CLIENT_ID || validation.value(QStringLiteral("user_id")).toString() != channelId) {
				if (*failed)
					(*failed)(localApiError(QStringLiteral("validate_token"), QStringLiteral("Twitch.Error.InvalidCredential"),
								QStringLiteral("The Twitch token does not belong to this channel."), 401));
				return;
			}
			if (!hasManageBroadcastScope(validation)) {
				if (*failed)
					(*failed)(localApiError(QStringLiteral("validate_token"), QStringLiteral("Twitch.Error.Reauthorize"),
								QStringLiteral("Twitch authorization must be renewed to manage broadcast information."), 401));
				return;
			}

			const qint64 expiresIn = validation.value(QStringLiteral("expires_in")).toVariant().toLongLong();
			if (expiresIn > 0) {
				platform->m_token.expiresIn = expiresIn;
				platform->m_token.createTimeMs = QDateTime::currentMSecsSinceEpoch();
				platform->m_token.validUntilMs = platform->m_token.createTimeMs + qMax<qint64>(0, expiresIn - 180) * 1000;
			}

			QJsonArray contentLabels;
			for (const auto &id : writableContentClassificationLabelIds()) {
				contentLabels.append(QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("is_enabled"), liveInfo.contentClassificationLabelIds.contains(id)}});
			}
			QJsonObject body{
				{QStringLiteral("title"), liveInfo.title},
				{QStringLiteral("game_id"), liveInfo.category.id},
				{QStringLiteral("broadcaster_language"), liveInfo.broadcasterLanguage},
				{QStringLiteral("tags"), QJsonArray::fromStringList(liveInfo.tags)},
				{QStringLiteral("content_classification_labels"), contentLabels},
				{QStringLiteral("is_branded_content"), liveInfo.brandedContent},
			};

			auto modifyRequestId = std::make_shared<TwitchApi::RequestId>(TwitchApi::InvalidRequestId);
			*modifyRequestId = platform->m_api->modifyChannel(
				platform->m_token.tokenType, platform->m_token.accessToken, channelId, body,
				[weakSelf, channelId, liveInfo, generation, ok, modifyRequestId]() mutable {
					auto current = weakSelf.lock();
					if (!current)
						return;
					current->untrackRequest(RequestScope::LiveInfo, *modifyRequestId);
					if (!current->isScopeCurrent(RequestScope::LiveInfo, generation))
						return;
					current->updateLiveInfoCache(channelId, liveInfo);
					if (*ok)
						(*ok)();
				},
				[weakSelf, channelId, liveInfo, generation, allowRefresh, ok, failed, modifyRequestId](const TwitchApiError &error) mutable {
					auto current = weakSelf.lock();
					if (!current)
						return;
					current->untrackRequest(RequestScope::LiveInfo, *modifyRequestId);
					if (!current->isScopeCurrent(RequestScope::LiveInfo, generation))
						return;
					if (error.httpStatus == 401 && allowRefresh) {
						current->refreshAccessToken(
							RequestScope::LiveInfo, generation,
							[weakSelf, channelId, liveInfo, generation, ok, failed]() {
								if (auto retryPlatform = weakSelf.lock())
									retryPlatform->saveLiveInfoImpl(channelId, liveInfo, generation, false, ok, failed);
							},
							[weakSelf, channelId, failed](const TwitchApiError &refreshError) {
								if (auto retryPlatform = weakSelf.lock())
									retryPlatform->setLiveInfoError(channelId, true);
								if (*failed)
									(*failed)(refreshError);
							});
						return;
					}
					current->setLiveInfoError(channelId, true);
					if (*failed)
						(*failed)(error);
				});
			platform->trackRequest(RequestScope::LiveInfo, *modifyRequestId);
		},
		[weakSelf, channelId, liveInfo, generation, allowRefresh, ok, failed, validateRequestId](const TwitchApiError &error) mutable {
			auto platform = weakSelf.lock();
			if (!platform)
				return;
			platform->untrackRequest(RequestScope::LiveInfo, *validateRequestId);
			if (!platform->isScopeCurrent(RequestScope::LiveInfo, generation))
				return;
			if (error.httpStatus == 401 && allowRefresh) {
				platform->refreshAccessToken(
					RequestScope::LiveInfo, generation,
					[weakSelf, channelId, liveInfo, generation, ok, failed]() {
						if (auto retryPlatform = weakSelf.lock())
							retryPlatform->saveLiveInfoImpl(channelId, liveInfo, generation, false, ok, failed);
					},
					[failed](const TwitchApiError &refreshError) {
						if (*failed)
							(*failed)(refreshError);
					});
				return;
			}
			if (*failed)
				(*failed)(error);
		});
	trackRequest(RequestScope::LiveInfo, *validateRequestId);
}

void TwitchPlatform::updateLiveInfoCache(const QString &channelId, const TwitchLiveInfoState &liveInfo)
{
	setLiveInfoError(channelId, false);
	auto bundle = m_liveInfoByChannelId.value(channelId);
	bundle.liveInfo = liveInfo;
	m_liveInfoByChannelId.insert(channelId, bundle);
	for (auto &channel : m_channelData) {
		if (channel.id != channelId)
			continue;
		channel.raw.insert(QStringLiteral("title"), liveInfo.title);
		channel.raw.insert(QStringLiteral("category"), liveInfo.category.name);
		channel.raw.insert(QStringLiteral("game_id"), liveInfo.category.id);
		channel.raw.insert(QStringLiteral("broadcaster_language"), liveInfo.broadcasterLanguage);
		channel.raw.insert(QStringLiteral("tags"), QJsonArray::fromStringList(liveInfo.tags));
		channel.raw.insert(QStringLiteral("content_classification_labels"), QJsonArray::fromStringList(liveInfo.contentClassificationLabelIds));
		channel.raw.insert(QStringLiteral("is_branded_content"), liveInfo.brandedContent);
		if (auto current = std::dynamic_pointer_cast<TwitchChannel>(getChannelById(channelId)))
			current->updateBasicData(channel);
		persistDashboardState();
		break;
	}
}

bool TwitchPlatform::validateLiveInfoForChannel(const QString &channelId) const
{
	if (hasLiveInfoError(channelId))
		return false;

	const QString title = getLiveTitle(channelId);
	return !title.trimmed().isEmpty();
}

QString TwitchPlatform::getLiveTitle(const QString &channelId) const
{
	if (m_liveInfoByChannelId.contains(channelId))
		return m_liveInfoByChannelId.value(channelId).liveInfo.title;

	for (const auto &channel : m_channelData) {
		if (channel.id == channelId)
			return channel.raw.value(QStringLiteral("title")).toString();
	}
	return {};
}

void TwitchPlatform::setLiveInfoError(const QString &channelId, bool hasError)
{
	if (hasError)
		m_liveInfoErrorChannelIds.insert(channelId);
	else
		m_liveInfoErrorChannelIds.remove(channelId);
}

bool TwitchPlatform::hasLiveInfoError(const QString &channelId) const
{
	return m_liveInfoErrorChannelIds.contains(channelId);
}

void TwitchPlatform::refreshChannelMetadata(const QString &channelId, std::function<void(bool)> &&done)
{
	if (channelId.isEmpty() || m_token.accessToken.isEmpty()) {
		if (done)
			done(false);
		return;
	}
	const quint64 generation = m_requestGeneration;
	const auto weakSelf = weak_from_this();
	const auto completion = std::make_shared<std::function<void(bool)>>(std::move(done));
	m_api->requestChannelInfo(
		m_token.tokenType, m_token.accessToken, channelId,
		[weakSelf, generation, channelId, completion](const QJsonObject &response) mutable {
			auto platform = weakSelf.lock();
			if (!platform || generation != platform->m_requestGeneration) {
				if (*completion)
					(*completion)(false);
				return;
			}
			const auto data = response.value(QStringLiteral("data")).toArray();
			if (data.isEmpty()) {
				if (*completion)
					(*completion)(false);
				return;
			}
			const auto channelObject = data.first().toObject();
			TwitchLiveInfoState liveInfo;
			liveInfo.title = channelObject.value(QStringLiteral("title")).toString();
			liveInfo.category.id = channelObject.value(QStringLiteral("game_id")).toString();
			liveInfo.category.name = channelObject.value(QStringLiteral("game_name")).toString();
			liveInfo.broadcasterLanguage = channelObject.value(QStringLiteral("broadcaster_language")).toString();
			for (const auto &tag : channelObject.value(QStringLiteral("tags")).toArray()) {
				if (tag.isString())
					liveInfo.tags.append(tag.toString());
			}
			liveInfo.contentClassificationLabelIds = parseSelectedContentClassificationLabels(channelObject.value(QStringLiteral("content_classification_labels")).toArray());
			liveInfo.brandedContent = channelObject.value(QStringLiteral("is_branded_content")).toBool();
			platform->updateLiveInfoCache(channelId, liveInfo);
			if (*completion)
				(*completion)(true);
		},
		[weakSelf, completion](const TwitchApiError &error) mutable {
			if (*completion) {
				(*completion)(false);
			} else if (auto platform = weakSelf.lock()) {
				platform->showApiError(mainWindow(), error);
			}
		});
}

void TwitchPlatform::startChatForCurrentChannel()
{
	if (!m_chat)
		return;
	if (m_channels.size() != 1) {
		m_chat->remove();
		return;
	}
	if (const auto channel = std::dynamic_pointer_cast<TwitchChannel>(m_channels.first()))
		m_chat->show(channel->login());
}

void TwitchPlatform::showApiError(QWidget *parent, const TwitchApiError &error) const
{
	const QString key = twitchErrorCode(error, error.operation);
	showMessage(parent, key, error.message.isEmpty() ? QStringLiteral("Twitch request failed.") : error.message);
}

void TwitchPlatform::showMessage(QWidget *parent, const QString &key, const QString &fallback) const
{
	TwitchErrorPresenter::show(parent ? parent : mainWindow(), key, fallback);
}

pls::PlatformError TwitchPlatform::makePlatformError(const TwitchApiError &error, bool handled)
{
	pls::PlatformError result;
	auto message = QString::fromUtf8(obs_module_text(twitchErrorCode(error, error.operation).toUtf8().constData()));
	result.type = isTwitchTokenExpiredError(error) ? pls::PlatformError::Type::TokenExpired : pls::PlatformError::Type::Other;

	result.message = message;
	result.handledByPlatform = handled;
	result.prismCode = message;
	result.operation = error.operation;
	return result;
}

pls::PlatformLoginError TwitchPlatform::makeLoginError(const TwitchApiError &error, bool handled)
{
	pls::PlatformLoginError result;
	result.error = makePlatformError(error, handled);
	return result;
}
