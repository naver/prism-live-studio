/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "BandPlatform.h"

#include "BandChannel.h"

#include <ChannelAuthorization.h>

#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QJsonArray>
#include <QUrl>

#include <IChannelDashboard.h>
#include <InstanceManager.h>
#include <libprism.h>
#include <libutils-api.h>
#include <obs-module.h>
#include <pls-net-url.hpp>

#include <memory>
#include <utility>

namespace {
QString jsonValueString(const QJsonObject &object, const QString &path)
{
	QJsonValue value = object;
	for (const auto &part : path.split(QLatin1Char('.'))) {
		if (!value.isObject())
			return {};
		value = value.toObject().value(part);
	}
	if (value.isString())
		return value.toString();
	if (value.isDouble())
		return QString::number(value.toInt());
	return {};
}

QString jsonString(const QJsonObject &object, const QStringList &keys)
{
	for (const auto &key : keys) {
		const QString value = jsonValueString(object, key);
		if (!value.isEmpty())
			return value;
	}
	return {};
}

QJsonArray bandsArray(const QJsonObject &object)
{
	if (object.value(QStringLiteral("bands")).isArray())
		return object.value(QStringLiteral("bands")).toArray();
	const auto data = object.value(QStringLiteral("data"));
	if (data.isObject() && data.toObject().value(QStringLiteral("bands")).isArray())
		return data.toObject().value(QStringLiteral("bands")).toArray();
	const auto resultData = object.value(QStringLiteral("result_data"));
	if (resultData.isObject() && resultData.toObject().value(QStringLiteral("bands")).isArray())
		return resultData.toObject().value(QStringLiteral("bands")).toArray();
	return {};
}

BandApiError tokenExpiredError(const QString &operation, const QString &message)
{
	BandApiError error;
	error.httpStatus = 401;
	error.operation = operation;
	error.apiCode = QStringLiteral("401");
	error.message = message;
	return error;
}

QString bandText(const char *key, const QString &fallback)
{
	const char *text = obs_module_text(key);
	if (text && *text) {
		const QString translated = QString::fromUtf8(text);
		if (translated != QString::fromUtf8(key))
			return translated;
	}
	return fallback;
}

void setEmptyChannelButton(pls::PlatformError &error)
{
	const QUrl url(CHANNEL_BAND_HOME_URL);
	if (!pls::platform_url::isHttps(url))
		return;
	pls::PlatformError::Button button;
	button.btns[QDialogButtonBox::Ok] = bandText("Band.Error.GotoBand", QStringLiteral("Go to Band"));
	button.btns[QDialogButtonBox::Cancel] = bandText("Band.Error.Cancel", QStringLiteral("Cancel"));
	button.defaultBtn = QDialogButtonBox::Ok;
	button.act[QDialogButtonBox::Ok] = [url]() { QDesktopServices::openUrl(url); };
	error.btn = button;
}

pls::PlatformLoginError makeBandLoginError(const QString &operation)
{
	pls::PlatformLoginError result;
	result.error.type = pls::PlatformError::Type::Other;
	result.error.message = bandText("Channels.Check.Login.Error", QStringLiteral("Login failed. Please try again."));
	result.error.operation = operation;
	result.error.handledByPlatform = false;
	return result;
}

} // namespace

bool BandPlatform::TokenState::isValid() const
{
	return !accessToken.isEmpty() && (validUntilMs <= 0 || QDateTime::currentMSecsSinceEpoch() < validUntilMs);
}

QJsonObject BandPlatform::TokenState::toJson() const
{
	return {{QStringLiteral("access_token"), accessToken},
		{QStringLiteral("refresh_token"), refreshToken},
		{QStringLiteral("token_type"), tokenType},
		{QStringLiteral("expires_in"), expiresIn},
		{QStringLiteral("create_time_ms"), createdAtMs},
		{QStringLiteral("valid_until_ms"), validUntilMs}};
}

std::optional<BandPlatform::TokenState> BandPlatform::TokenState::fromJson(const QJsonObject &json)
{
	TokenState token;
	token.accessToken = json.value(QStringLiteral("access_token")).toString();
	if (token.accessToken.isEmpty())
		token.accessToken = json.value(QStringLiteral("accessToken")).toString();
	if (token.accessToken.isEmpty())
		return std::nullopt;
	token.refreshToken = json.value(QStringLiteral("refresh_token")).toString();
	if (token.refreshToken.isEmpty())
		token.refreshToken = json.value(QStringLiteral("refreshToken")).toString();
	token.tokenType = json.value(QStringLiteral("token_type")).toString(QStringLiteral("Bearer"));
	token.expiresIn = json.value(QStringLiteral("expires_in")).toVariant().toLongLong();
	token.createdAtMs = json.value(QStringLiteral("create_time_ms")).toVariant().toLongLong();
	token.validUntilMs = json.value(QStringLiteral("valid_until_ms")).toVariant().toLongLong();
	if (token.createdAtMs <= 0)
		token.createdAtMs = QDateTime::currentMSecsSinceEpoch();
	if (token.validUntilMs <= 0 && token.expiresIn > 0)
		token.validUntilMs = token.createdAtMs + qMax<qint64>(0, token.expiresIn - 180) * 1000;
	return token;
}

BandPlatform::BandPlatform() : m_api(std::make_shared<BandApi>()) {}

BandPlatform::~BandPlatform()
{
	closeLoginBrowser();
	deactivateAppliedData();
	if (m_api)
		m_api->abortAllRequests();
}

pls::PlatformId BandPlatform::id() const
{
	return pls::PlatformId::Band;
}

QString BandPlatform::displayName() const
{
	return QStringLiteral("BAND");
}

QStringList BandPlatform::syncName() const
{
	return {getEnumName(), QStringLiteral("BAND")};
}

QString BandPlatform::addChannelCardIcon(const QString &platformKey, pls::IOBSThemeAPIPtr theme) const
{
	Q_UNUSED(platformKey)
	if (theme && theme->isDark() && !theme->isPrism())
		return QStringLiteral("prism-band-platform:images/Dark/channel/btn_addch_band_on.svg");
	return QStringLiteral("prism-band-platform:images/btn_addch_band_on.svg");
}

QIcon BandPlatform::channelIcon(bool isError) const
{
	const char *path = obs_module_file(isError ? "resources/images/Dark/channel/ic-channel-band-error.svg" : "resources/images/Dark/channel/ic-channel-band-normal.svg");
	if (!path)
		return {};
	const QIcon icon(QString::fromUtf8(path));
	bfree(const_cast<char *>(path));
	return icon;
}

void BandPlatform::login(pls::PlatformLoginSource source, QWidget *parent, std::function<void()> &&onChannelListLoading,
				 std::function<void(pls::PlatformLoginResult)> &&ok,
				 std::function<void(pls::PlatformLoginError)> &&failed)
{
	if (source != pls::PlatformLoginSource::User) {
		if (failed) {
			failed(makeBandLoginError(QStringLiteral("login")));
		}
		return;
	}

	closeLoginBrowser();
	const quint64 generation = ++m_requestGeneration;
	auto completion = std::make_shared<LoginCompletion>();
	completion->ok = std::move(ok);
	completion->failed = std::move(failed);
	completion->onChannelListLoading = std::move(onChannelListLoading);
	openLoginBrowser(parent, generation, completion);
}

void BandPlatform::openLoginBrowser(QWidget *parent, quint64 generation, const std::shared_ptr<LoginCompletion> &completion)
{
	if (!bandPlatformConfigured()) {
		completion->completed = true;
		if (completion->failed) {
			auto error = makeBandLoginError(QStringLiteral("login"));
			error.error.message = QObject::tr("Configure the BAND OAuth client ID and secret before connecting this channel.");
			completion->failed(error);
		}
		return;
	}

	const auto selfGuard = shared_from_this();
	QPointer<QDialog> dialog = pls::authorizeChannel(parent, QUrl(CHANNEL_BAND_LOGIN), CHANNEL_BAND_ID, {}, {},
		[weak = weak_from_this(), generation, completion](const pls::ChannelAuthorizationResult &result) {
			auto self = weak.lock();
			if (!self || generation != self->m_requestGeneration || completion->completed || pls_is_app_exiting())
				return;
			self->m_loginBrowser.clear();
			if (result.success) {
				self->completeLoginWithCode(result.code, generation, completion);
				return;
			}
			completion->completed = true;
			if (completion->failed) {
				auto error = makeBandLoginError(QStringLiteral("login"));
				error.canceled = result.canceled;
				if (!result.errorMessage.isEmpty())
					error.error.message = result.errorMessage;
				completion->failed(error);
			}
		}, pls::ChannelAuthorizationState::RedirectPath);
	if (generation == m_requestGeneration && !completion->completed)
		m_loginBrowser = dialog;
}

void BandPlatform::completeLoginWithCode(const QString &code, quint64 generation, const std::shared_ptr<LoginCompletion> &completion)
{
	const auto weakSelf = weak_from_this();
	m_api->exchangeCode(
		code,
		[weakSelf, generation, completion](const QJsonObject &response) {
			if (pls_is_app_exiting())
				return;
			auto self = weakSelf.lock();
			if (!self || generation != self->m_requestGeneration || completion->completed)
				return;
			auto token = TokenState::fromJson(response);
			if (!token) {
				completion->completed = true;
				if (completion->failed) {
					completion->failed(makeBandLoginError(QStringLiteral("login")));
				}
				return;
			}
			self->m_token = *token;
			self->m_loggedIn = true;
			self->loadChannelsWithToken(
				self->m_token, generation,
				[weakSelf, completion](pls::PlatformLoginResult result) mutable {
					if (pls_is_app_exiting())
						return;
					auto self = weakSelf.lock();
					if (!self || completion->completed)
						return;
					completion->completed = true;
					if (completion->ok)
						completion->ok(std::move(result));
				},
				[weakSelf, completion](pls::PlatformLoginError error) mutable {
					if (pls_is_app_exiting())
						return;
					auto self = weakSelf.lock();
					if (!self || completion->completed)
						return;
					completion->completed = true;
					self->m_loggedIn = false;
					if (completion->failed)
						completion->failed(std::move(error));
				},
				false, completion->onChannelListLoading);
		},
		[weakSelf, completion](const BandApiError &apiError) {
			if (pls_is_app_exiting())
				return;
			auto self = weakSelf.lock();
			if (!self || completion->completed)
				return;
			completion->completed = true;
			if (completion->failed) {
				pls::PlatformLoginError error;
				error.error = makePlatformError(apiError, QStringLiteral("login"));
				completion->failed(error);
			}
		});
}

void BandPlatform::logout()
{
	++m_requestGeneration;
	closeLoginBrowser();
	deactivateAppliedData();
	if (m_api)
		m_api->abortAllRequests();
}

bool BandPlatform::apply(const pls::PlatformState &data)
{
	const auto token = TokenState::fromJson(data.token);
	if (!token || data.channels.isEmpty())
		return false;
	m_token = *token;
	commitChannels(data.channels);
	m_loggedIn = true;
	return true;
}

pls::PlatformState BandPlatform::save() const
{
	return {m_token.toJson(), m_channelData};
}

pls::ILiveChannels BandPlatform::getChannels() const
{
	return m_channels;
}

pls::ILiveChannelPtr BandPlatform::getChannelById(const QString &channelId) const
{
	for (const auto &channel : m_channels) {
		if (channel && channel->id() == channelId)
			return channel;
	}
	return {};
}

void BandPlatform::refreshChannels(std::function<void(const pls::ILiveChannels &channels)> &&ok,
					  std::function<void(const pls::PlatformError &err)> &&failed)
{
	loadChannelsForRefresh(std::move(ok), std::move(failed), true);
}

void BandPlatform::deactivateAppliedData()
{
	m_refreshWaiters.clear();
	m_refreshInFlight = false;
	m_channels.clear();
	m_channelData.clear();
	m_token = {};
	m_loggedIn = false;
}

bool BandPlatform::needsLogin(pls::PlatformLoginSource source) const
{
	return source == pls::PlatformLoginSource::User && !m_loggedIn;
}

void BandPlatform::loadChannelsWithToken(const TokenState &token, quint64 generation, std::function<void(pls::PlatformLoginResult)> ok,
						 std::function<void(pls::PlatformLoginError)> failed, bool allowRefresh,
						 std::function<void()> onChannelListLoading)
{
	if (generation != m_requestGeneration)
		return;
	if (onChannelListLoading)
		onChannelListLoading();
	const auto weakSelf = weak_from_this();
	m_api->requestProfile(
		token.accessToken,
		[weakSelf, token, generation, ok, failed, allowRefresh](const QJsonObject &profile) mutable {
			auto self = weakSelf.lock();
			if (!self || generation != self->m_requestGeneration)
				return;
			self->requestBands(
				token, generation,
				[weakSelf, token, generation, ok, failed](const QList<pls::PlatformChannelData> &data) mutable {
					auto self = weakSelf.lock();
					if (!self || generation != self->m_requestGeneration)
						return;
					if (data.isEmpty()) {
						if (failed) {
							pls::PlatformLoginError loginError;
							loginError.error.type = pls::PlatformError::Type::EmptyChannel;
							loginError.error.message = bandText(
								"Band.Error.EmptyChannel",
								QStringLiteral("This BAND account has no groups. Open BAND to join or create one."));
							setEmptyChannelButton(loginError.error);
							failed(loginError);
						}
						return;
					}
					self->commitChannels(data);
					if (ok)
						ok({token.toJson(), self->m_channelData});
				},
				[failed](const BandApiError &error) mutable {
					if (failed) {
						pls::PlatformLoginError loginError;
						loginError.error = makePlatformError(error, QStringLiteral("channels"));
						failed(loginError);
					}
				},
				allowRefresh);
		},
		[weakSelf, token, generation, ok, failed, allowRefresh](const BandApiError &error) mutable {
			auto self = weakSelf.lock();
			if (!self || generation != self->m_requestGeneration)
				return;
			if (allowRefresh && isBandTokenExpiredError(error)) {
				if (self->m_token.refreshToken.isEmpty()) {
					PLS_WARN("BandPlatform", "[loadChannelsWithToken] token expired and no refresh token is available");
					if (failed) {
						pls::PlatformLoginError loginError;
						loginError.error = makePlatformError(error, QStringLiteral("profile"));
						failed(loginError);
					}
					return;
				}
				self->refreshAccessToken([weakSelf, token, generation, ok = std::move(ok), failed = std::move(failed), error](bool refreshed) mutable {
					auto self = weakSelf.lock();
					if (!self || generation != self->m_requestGeneration)
						return;
					if (refreshed)
						self->loadChannelsWithToken(self->m_token, generation, std::move(ok), std::move(failed), false);
					else if (failed) {
						pls::PlatformLoginError loginError;
						loginError.error = makePlatformError(error, QStringLiteral("channels"));
						failed(loginError);
					}
				});
				return;
			}
			if (failed) {
				pls::PlatformLoginError loginError;
				loginError.error = makePlatformError(error, QStringLiteral("profile"));
				failed(loginError);
			}
		});
}

void BandPlatform::loadChannelsForRefresh(std::function<void(const pls::ILiveChannels &channels)> &&ok,
							  std::function<void(const pls::PlatformError &err)> &&failed, bool allowRefresh)
{
	const quint64 generation = ++m_requestGeneration;
	const auto token = m_token;
	if (token.accessToken.isEmpty()) {
		if (failed)
			failed(makePlatformError(tokenExpiredError(QStringLiteral("channels"), QStringLiteral("The BAND access token is unavailable.")), QStringLiteral("channels")));
		return;
	}
	if (!token.isValid()) {
		if (allowRefresh) {
			const auto weakSelf = weak_from_this();
			refreshAccessToken([weakSelf, ok = std::move(ok), failed = std::move(failed)](bool refreshed) mutable {
				auto self = weakSelf.lock();
				if (!self)
					return;
				if (refreshed) {
					self->loadChannelsForRefresh(std::move(ok), std::move(failed), false);
					return;
				}
				if (failed)
					failed(self->makePlatformError(tokenExpiredError(QStringLiteral("refresh_token"), QStringLiteral("The BAND access token has expired.")), QStringLiteral("refresh_token")));
			});
			return;
		}
		if (failed)
			failed(makePlatformError(tokenExpiredError(QStringLiteral("channels"), QStringLiteral("The BAND access token has expired.")), QStringLiteral("channels")));
		return;
	}
	const auto weakSelf = weak_from_this();
	requestBands(
		token, generation,
		[weakSelf, ok, failed](const QList<pls::PlatformChannelData> &data) mutable {
			auto self = weakSelf.lock();
			if (!self)
				return;
			if (data.isEmpty()) {
				if (failed) {
					BandApiError error;
					error.apiCode = QStringLiteral("EMPTY_CHANNEL");
					error.operation = QStringLiteral("channels");
					failed(makePlatformError(error, QStringLiteral("channels")));
				}
				return;
			}
			self->commitChannels(data);
			if (ok)
				ok(self->m_channels);
		},
		[weakSelf, failed](const BandApiError &error) mutable {
			auto self = weakSelf.lock();
			if (self && failed)
				failed(makePlatformError(error, QStringLiteral("channels")));
		},
		allowRefresh);
}

void BandPlatform::requestBands(const TokenState &token, quint64 generation, std::function<void(const QList<pls::PlatformChannelData> &)> ok,
					BandApiErrorCallback failed, bool allowRefresh)
{
	const auto weakSelf = weak_from_this();
	m_api->requestBands(
		token.accessToken,
		[weakSelf, token, generation, ok](const QJsonObject &response) mutable {
			auto self = weakSelf.lock();
			if (!self || generation != self->m_requestGeneration)
				return;
			QList<pls::PlatformChannelData> data;
			QSet<QString> ids;
			for (const auto &value : bandsArray(response)) {
				if (!value.isObject())
					continue;
				const auto band = value.toObject();
				const QString id = jsonString(band, {QStringLiteral("band_key"), QStringLiteral("id")});
				const QString name = jsonString(band, {QStringLiteral("name"), QStringLiteral("band_name")});
				if (id.isEmpty() || name.isEmpty() || ids.contains(id))
					continue;
				ids.insert(id);
				data.append({id, name, band});
			}
			if (data.isEmpty()) {
				if (ok)
					ok({});
				return;
			}
			if (ok)
				ok(data);
		},
		[weakSelf, token, generation, ok, failed, allowRefresh](const BandApiError &error) mutable {
			auto self = weakSelf.lock();
			if (!self || generation != self->m_requestGeneration)
				return;
			if (allowRefresh && isBandTokenExpiredError(error)) {
				if (self->m_token.refreshToken.isEmpty()) {
					PLS_WARN("BandPlatform", "[requestBands] token expired and no refresh token is available");
					if (failed)
						failed(error);
					return;
				}
				self->refreshAccessToken([weakSelf, generation, ok = std::move(ok), failed = std::move(failed), error](bool refreshed) mutable {
					auto self = weakSelf.lock();
					if (!self || generation != self->m_requestGeneration)
						return;
					if (refreshed)
						self->requestBands(self->m_token, generation, std::move(ok), std::move(failed), false);
					else if (failed) {
						PLS_WARN("BandPlatform", "[requestBands] token refresh failed; returning token expired");
						failed(error);
					}
				});
				return;
			}
			if (failed)
				failed(error);
		});
}

void BandPlatform::refreshAccessToken(std::function<void(bool)> completed)
{
	if (completed)
		m_refreshWaiters.append(std::move(completed));
	if (m_refreshInFlight)
		return;
	if (m_token.refreshToken.isEmpty()) {
		finishRefreshWaiters(false);
		return;
	}
	m_refreshInFlight = true;
	const TokenState baseToken = m_token;
	const auto weakSelf = weak_from_this();
	m_api->refreshToken(
		baseToken.refreshToken,
		[weakSelf, baseToken](const QJsonObject &response) {
			auto self = weakSelf.lock();
			if (!self)
				return;
			auto token = TokenState::fromJson(response);
			if (!token) {
				self->m_loggedIn = false;
				self->finishRefreshWaiters(false);
				return;
			}
			if (token->refreshToken.isEmpty())
				token->refreshToken = baseToken.refreshToken;
			const bool sameBase = self->m_token.accessToken == baseToken.accessToken && self->m_token.refreshToken == baseToken.refreshToken;
			if (!sameBase && self->m_loggedIn && self->m_token.isValid()) {
				self->finishRefreshWaiters(true);
				return;
			}
			if (!sameBase) {
				self->m_loggedIn = false;
				self->finishRefreshWaiters(false);
				return;
			}
			self->m_token = *token;
			self->m_loggedIn = true;
			if (const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard))
				dashboard->storePlatformState(self->id(), self->save());
			self->finishRefreshWaiters(true);
		},
		[weakSelf, baseToken](const BandApiError &) {
			auto self = weakSelf.lock();
			if (!self)
				return;
			if (self->m_token.accessToken != baseToken.accessToken || self->m_token.refreshToken != baseToken.refreshToken) {
				self->finishRefreshWaiters(self->m_loggedIn && self->m_token.isValid());
				return;
			}
			self->m_loggedIn = false;
			self->finishRefreshWaiters(false);
		});
}

void BandPlatform::finishRefreshWaiters(bool success)
{
	m_refreshInFlight = false;
	const auto waiters = std::exchange(m_refreshWaiters, {});
	for (const auto &waiter : waiters) {
		if (waiter)
			waiter(success);
	}
}

void BandPlatform::commitChannels(const QList<pls::PlatformChannelData> &data)
{
	m_channels.clear();
	m_channelData.clear();
	for (const auto &group : data) {
		// A stored group from an earlier build may also contain broadcast data.
		pls::PlatformChannelData account{group.id, group.name, {}};
		for (const auto *key : {"band_key", "share_url", "cover", "member_count"})
			account.raw.insert(QLatin1String(key), group.raw.value(QLatin1String(key)));
		m_channels.append(std::make_shared<BandChannel>(weak_from_this(), account));
		m_channelData.append(std::move(account));
	}
}

void BandPlatform::closeLoginBrowser()
{
	if (m_loginBrowser) {
		m_loginBrowser->close();
		m_loginBrowser = nullptr;
	}
}

pls::PlatformError BandPlatform::makePlatformError(const BandApiError &error, const QString &operation)
{
	pls::PlatformError result;
	result.type = error.apiCode == QStringLiteral("EMPTY_CHANNEL")
			      ? pls::PlatformError::Type::EmptyChannel
			      : isBandTokenExpiredError(error) ? pls::PlatformError::Type::TokenExpired : pls::PlatformError::Type::Other;
	if (error.apiCode == QStringLiteral("EMPTY_CHANNEL")) {
		result.message = bandText(
			"Band.Error.EmptyChannel",
			QStringLiteral("This BAND account has no groups. Open BAND to join or create one."));
	} else {
		const QByteArray errorKey = bandApiErrorCode(error).toUtf8();
		result.message = bandText(errorKey.constData(), error.message.isEmpty() ? QStringLiteral("BAND request failed.") : error.message);
	}
	if (result.type == pls::PlatformError::Type::EmptyChannel)
		setEmptyChannelButton(result);
	result.operation = operation;
	result.handledByPlatform = false;
	return result;
}
