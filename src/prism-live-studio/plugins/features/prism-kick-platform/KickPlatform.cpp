/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "KickPlatform.h"
#include "KickAuth.h"
#include "KickChannel.h"
#include "KickChatController.h"
#include "KickLocalizedText.h"
#include "KickLoginDialog.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QJsonArray>
#include <QNetworkReply>
#include <QPointer>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QUuid>
#include <QUrlQuery>
#include <utility>
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <ChannelLoginFailureLog.h>
#include <IChannelDashboard.h>
#include <InstanceManager.h>
#include <libprism.h>
#include <liblog.h>
#include <pls-net-url.hpp>

namespace {
using kick::moduleText;
using kick::sessionExpiredMessage;
using kick::tokenExpiredOrMessage;
constexpr const char *kModuleName = "KickPlatform";
constexpr const char *kInvalidGrantReason = "invalid_grant";
constexpr const char *kTokenExpiredReason = "token expired";

QString randomVerifier()
{
	static const QByteArray chars("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~");
	QByteArray result;
	result.reserve(96);
	for (int i = 0; i < 96; ++i)
		result.append(chars.at(QRandomGenerator::system()->bounded(chars.size())));
	return QString::fromLatin1(result);
}
QString localizedErrorMessage(const QString &message, const char *key, const char *fallback, bool tokenExpired = false)
{
	if (message.trimmed().compare(QStringLiteral("Host requires authentication"), Qt::CaseInsensitive) == 0)
		return moduleText("Kick.Login.HostRequiresAuthentication", "Host requires authentication.");
	if (tokenExpired)
		return sessionExpiredMessage();
	return moduleText(key, fallback);
}
QString localizedLoginError(const QString &message)
{
	return localizedErrorMessage(message, "Kick.Login.Failed", "Failed to log in to KICK. Please try again.");
}
bool isTokenExpiredError(const KickApiError &error)
{
	if (error.status == 401)
		return true;
	if (error.status >= 500)
		return false;
	// Some non-5xx auth failures identify expiration in the transport error text.
	const QString message = error.message.toLower();
	return message.contains(QLatin1String(kInvalidGrantReason)) || message.contains(QLatin1String(kTokenExpiredReason));
}
QString localizedLoginError(const KickApiError &error)
{
	if (error.status >= 500)
		return moduleText("Kick.LiveInfo.ServiceUnavailable", "KICK is temporarily unavailable. Please try again later.");
	if (error.status == 0 && error.networkError != QNetworkReply::NoError)
		return moduleText("Kick.Login.NetworkError", "A network error has occurred. Please try again.");
	return localizedLoginError(error.message);
}
QString liveInfoErrorMessage(const KickApiError &error, const char *fallbackKey, const char *fallback)
{
	if (isTokenExpiredError(error))
		return sessionExpiredMessage();
	if (error.status >= 500)
		return moduleText("Kick.LiveInfo.ServiceUnavailable", "KICK is temporarily unavailable. Please try again later.");
	if (error.status == 0 && error.networkError != QNetworkReply::NoError)
		return moduleText("Kick.LiveInfo.CategoryNetworkError", "A network error occurred.");
	return moduleText(fallbackKey, fallback);
}
void showChannelRefreshServerError(std::function<bool()> isCurrent)
{
	pls_async_call_mt([isCurrent = std::move(isCurrent)] {
		if (!isCurrent || !isCurrent())
			return;
		pls_check_app_exiting();
		pls_alert_view(static_cast<QWidget *>(obs_frontend_get_main_window()), moduleText("Kick.Channel.ServerTemporaryErrorTitle", "Notice"),
				       moduleText("Kick.Channel.ServerTemporaryError", "A temporary error occurred on the KICK server. Please try again in a moment."),
				       {{QDialogButtonBox::Ok, moduleText("Kick.Login.PermissionAlertConfirm", "OK")}}, QDialogButtonBox::Ok);
	});
}
QList<pls::PlatformChannelData> parseKickChannels(const QJsonObject &users, const QJsonObject &channels)
{
	const auto userList = users.value(QStringLiteral("data")).toArray();
	const auto channelList = channels.value(QStringLiteral("data")).toArray();
	if (userList.isEmpty() || channelList.isEmpty())
		return {};
	const auto user = userList.first().toObject();
	const auto raw = channelList.first().toObject();
	pls::PlatformChannelData data;
	data.id = user.value(QStringLiteral("user_id")).toVariant().toString();
	data.name = user.value(QStringLiteral("name")).toString();
	const QString slug = raw.value(QStringLiteral("slug")).toString();
	if (data.name.isEmpty())
		data.name = user.value(QStringLiteral("username")).toString();
	if (data.id.isEmpty() || data.name.isEmpty() || slug.isEmpty())
		return {};
	QJsonObject stream = raw.value(QStringLiteral("stream")).toObject();
	stream.remove(QStringLiteral("key"));
	data.raw = {{QStringLiteral("stream_title"), raw.value(QStringLiteral("stream_title"))},
		    {QStringLiteral("slug"), slug},
		    {QStringLiteral("profile_picture"), user.value(QStringLiteral("profile_picture")).toString()},
		    {QStringLiteral("category"), raw.value(QStringLiteral("category"))},
		    {QStringLiteral("stream"), stream}};
	return {data};
}
pls::PlatformError makeError(const KickApiError &error, bool tokenExpired = false, const char *key = "Kick.Login.Failed", const char *fallback = "Failed to log in to KICK. Please try again.",
			     bool channelRefreshError = false)
{
	pls::PlatformError result;
	if (channelRefreshError && error.status >= 500 && error.status < 600)
		result.message = moduleText("Kick.Channel.ServerTemporaryError", "A temporary error occurred on the KICK server. Please try again in a moment.");
	else
		result.message = localizedErrorMessage(error.message, key, fallback, tokenExpired);
	result.operation = error.operation;
	result.type = tokenExpired ? pls::PlatformError::Type::TokenExpired : pls::PlatformError::Type::Other;
	result.handledByPlatform = channelRefreshError && error.status >= 500 && error.status < 600;
	return result;
}
}

KickPlatform::KickPlatform() : m_api(std::make_shared<KickApi>()), m_chat(std::make_shared<KickChatController>()) {}
KickPlatform::~KickPlatform()
{
	deactivateAppliedData();
	if (m_api)
		m_api->abortAll();
}
pls::PlatformId KickPlatform::id() const
{
	return pls::PlatformId::Kick;
}
QString KickPlatform::displayName() const
{
	return QStringLiteral("KICK");
}
QStringList KickPlatform::syncName() const
{
	return {QStringLiteral("Kick")};
}
QString KickPlatform::addChannelCardIcon(const QString &, pls::IOBSThemeAPIPtr) const
{
	return QStringLiteral("prism-kick-platform:images/Dark/channel/btn_addch_kick_on.svg");
}
QIcon KickPlatform::channelIcon(bool isError) const
{
	const char *relativePath = isError ? "resources/images/Dark/channel/ic-channel-kick-error.svg" : "resources/images/Dark/channel/ic-channel-kick-normal.png";
	char *path = obs_module_file(relativePath);
	if (!path)
		return {};
	const QIcon icon(QString::fromUtf8(path));
	bfree(path);
	return icon;
}
QString KickPlatform::accessToken() const
{
	return m_token.value(QStringLiteral("access_token")).toString();
}

void KickPlatform::login(pls::PlatformLoginSource, QWidget *parent, std::function<void()> &&loading, std::function<void(pls::PlatformLoginResult)> &&ok,
			 std::function<void(pls::PlatformLoginError)> &&failed)
{
	Q_UNUSED(loading); // Keep the dashboard spinner off while the OAuth page remains available for retry.
	if (!kickPlatformConfigured()) {
		if (failed) {
			pls::PlatformLoginError error;
			error.error.message = QObject::tr("Configure the KICK OAuth client ID, secret and callback URL before connecting this channel.");
			failed(error);
		}
		return;
	}
	if (m_loginDialog) {
		if (failed) {
			pls::PlatformLoginError error;
			error.canceled = true;
			failed(error);
		}
		return;
	}

	const quint64 generation = ++m_generation;
	finishTokenRefresh(false);
	const QString verifier = randomVerifier();
	const QString state = QUuid::createUuid().toString(QUuid::Id128);
	const QByteArray digest = QCryptographicHash::hash(verifier.toUtf8(), QCryptographicHash::Sha256);
	const QString challenge = QString::fromLatin1(digest.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
	QUrl url(CHANNEL_KICK_LOGIN);
	QUrlQuery query;
	query.addQueryItem(QStringLiteral("client_id"), kickOAuthClientId());
	query.addQueryItem(QStringLiteral("redirect_uri"), kickOAuthRedirectUri());
	query.addQueryItem(QStringLiteral("response_type"), QStringLiteral("code"));
	query.addQueryItem(QStringLiteral("code_challenge"), challenge);
	query.addQueryItem(QStringLiteral("code_challenge_method"), QStringLiteral("S256"));
	query.addQueryItem(QStringLiteral("state"), state);
	query.addQueryItem(QStringLiteral("scope"), QStringLiteral("user:read channel:read channel:write chat:write streamkey:read events:subscribe moderation:ban kicks:read"));
	url.setQuery(query);
	const auto weak = weak_from_this();
	const auto initFailed = [weak, generation, failed](pls::PlatformLoginError error) {
		const auto self = weak.lock();
		if (!self || generation != self->m_generation)
			return;
		self->m_loginDialog.clear();
		if (failed)
			failed(error);
	};
	auto *dialog = new KickLoginDialog(parent, url, QUrl(kickOAuthRedirectUri()), state,
					   [weak, generation, verifier, ok = std::move(ok), failed = std::move(failed)](bool success, bool canceled, const QString &code,
															const QString &errorMessage) mutable {
						   const auto self = weak.lock();
						   if (!self || generation != self->m_generation)
							   return;
						   if (!success || code.isEmpty()) {
							   self->m_loginDialog.clear();
							   if (!errorMessage.isEmpty())
								   PLS_WARN(kModuleName, "KICK login failed: %s", errorMessage.toUtf8().constData());
							   if (failed) {
								   pls::PlatformLoginError error;
								   error.canceled = canceled;
								   error.error.message = errorMessage.isEmpty() ? moduleText("Kick.Login.Failed", "Failed to log in to KICK. Please try again.")
														: localizedLoginError(errorMessage);
								   failed(error);
							   }
							   return;
						   }
						   const QPointer<KickLoginDialog> loginDialog = self->m_loginDialog;
						   if (!loginDialog)
							   return;
						   self->handleAuthorizationCode(code, verifier, generation, loginDialog, ok, failed);
					   });
	m_loginDialog = dialog;
	dialog->setAttribute(Qt::WA_DeleteOnClose, true);
	QPointer<KickLoginDialog> dialogGuard(dialog);
	if (!dialog->init()) {
		const bool dialogDestroyedDuringInit = !dialogGuard;
		if (!dialogDestroyedDuringInit)
			delete dialog;
		pls::PlatformLoginError error;
		error.canceled = dialogDestroyedDuringInit;
		error.error.message = moduleText("Kick.Login.Failed", "Failed to log in to KICK. Please try again.");
		initFailed(error);
		return;
	}
	if (!dialogGuard)
		return;
	dialog->open();
}

void KickPlatform::handleAuthorizationCode(const QString &code, const QString &verifier, quint64 generation, QPointer<KickLoginDialog> loginDialog,
					  std::function<void(pls::PlatformLoginResult)> ok, std::function<void(pls::PlatformLoginError)> failed)
{
	const auto weak = weak_from_this();
	const auto handleRetryableLoginError = [weak, generation, loginDialog](const QString &message) {
		const auto platform = weak.lock();
		if (!platform || !platform->isCurrentLoginAttempt(generation, loginDialog))
			return;
		pls::logChannelLoginFailure(pls_platform_id_name(platform->id()));
		loginDialog->showRetryableLoginError(message);
	};
	const auto finishLoginDialog = [weak, generation, loginDialog] {
		const auto platform = weak.lock();
		if (!platform || !platform->isCurrentLoginAttempt(generation, loginDialog))
			return false;
		platform->m_loginDialog.clear();
		loginDialog->completeLogin();
		return true;
	};

	m_api->exchangeCode(
		code, verifier,
		[weak, generation, loginDialog, finishLoginDialog, ok, failed, handleRetryableLoginError](const QJsonObject &token) mutable {
			auto platform = weak.lock();
			if (!platform || !platform->isCurrentLoginAttempt(generation, loginDialog))
				return;
			const QByteArray scope = token.value(QStringLiteral("scope")).toString().toUtf8();
			PLS_INFO(kModuleName, "KICK OAuth token response scope: %s", scope.isEmpty() ? "<missing>" : scope.constData());
			QJsonObject normalized = token;
			const qint64 expires = normalized.value(QStringLiteral("expires_in")).toVariant().toLongLong();
			normalized.insert(QStringLiteral("expires_at_ms"), QDateTime::currentMSecsSinceEpoch() + qMax<qint64>(0, expires - 300) * 1000);
			const auto loaded = [finishLoginDialog, ok](pls::PlatformLoginResult result) mutable {
				if (!finishLoginDialog())
					return;
				if (ok)
					ok(std::move(result));
			};
			const auto loadFailed = [weak, generation, loginDialog, finishLoginDialog, failed, handleRetryableLoginError](pls::PlatformLoginError error) mutable {
				const auto platform = weak.lock();
				if (!platform || !platform->isCurrentLoginAttempt(generation, loginDialog))
					return;
				if (error.error.type == pls::PlatformError::Type::TokenExpired) {
					if (!finishLoginDialog())
						return;
					if (failed)
						failed(error);
					return;
				}
				handleRetryableLoginError(error.error.message);
			};
			// The login page stays available while retryable channel errors are shown.
			platform->loadChannels(normalized, generation, loginDialog, loaded, loadFailed);
		},
		[weak, generation, loginDialog, handleRetryableLoginError](const KickApiError &error) {
			const auto platform = weak.lock();
			if (platform && platform->isCurrentLoginAttempt(generation, loginDialog)) {
				const auto message = localizedLoginError(error);
				handleRetryableLoginError(message);
			}
		});
}

bool KickPlatform::isCurrentLoginAttempt(quint64 generation, const QPointer<KickLoginDialog> &loginDialog) const
{
	return generation == m_generation && loginDialog && m_loginDialog == loginDialog;
}

void KickPlatform::loadChannels(const QJsonObject &token, quint64 generation, QPointer<KickLoginDialog> loginDialog, std::function<void(pls::PlatformLoginResult)> ok,
				std::function<void(pls::PlatformLoginError)> failed)
{
	const QString access = token.value(QStringLiteral("access_token")).toString();
	if (access.isEmpty()) {
		if (failed) {
			pls::PlatformLoginError e;
			e.error.message = moduleText("Kick.Login.Failed", "Failed to log in to KICK. Please try again.");
			failed(e);
		}
		return;
	}
	const auto weak = weak_from_this();
	m_api->users(
		access,
		[weak, token, generation, loginDialog, ok, failed](const QJsonObject &users) mutable {
			auto self = weak.lock();
			if (!self || !self->isCurrentLoginAttempt(generation, loginDialog))
				return;
			const auto userRows = users.value(QStringLiteral("data")).toArray();
			const auto first = userRows.isEmpty() ? QJsonObject{} : userRows.at(0).toObject();
			QString uid = first.value(QStringLiteral("user_id")).toVariant().toString();
			if (uid.isEmpty()) {
				if (failed) {
					pls::PlatformLoginError e;
					e.error.message = moduleText("Kick.Login.RegisterRequired", "Please register your user account information and try again.");
					failed(e);
				}
				return;
			}
			self->m_api->channels(
				token.value(QStringLiteral("access_token")).toString(), uid,
				[weak, token, generation, loginDialog, users, ok, failed](const QJsonObject &channels) mutable {
					auto platform = weak.lock();
					if (!platform || !platform->isCurrentLoginAttempt(generation, loginDialog))
						return;
					auto parsed = parseKickChannels(users, channels);
					if (parsed.isEmpty()) {
						if (failed) {
							pls::PlatformLoginError e;
							e.error.message = moduleText("Kick.Login.RegisterRequired", "Please register your user account information and try again.");
							failed(e);
						}
						return;
					}
					platform->m_token = token;
					platform->commitChannels(parsed);
					platform->m_loggedIn = true;
					if (ok)
						ok({token, parsed});
				},
				[failed](const KickApiError &error) {
					if (failed) {
						pls::PlatformLoginError e;
						e.error = makeError(error, isTokenExpiredError(error));
						failed(e);
					}
				});
		},
		[failed](const KickApiError &error) {
			if (failed) {
				pls::PlatformLoginError e;
				e.error = makeError(error, isTokenExpiredError(error));
				failed(e);
			}
		});
}

void KickPlatform::logout()
{
	deactivateAppliedData();
	if (m_api)
		m_api->abortAll();
}
bool KickPlatform::apply(const pls::PlatformState &data)
{
	if (data.token.value(QStringLiteral("access_token")).toString().isEmpty() || data.channels.isEmpty())
		return false;
	m_token = data.token;
	commitChannels(data.channels);
	m_loggedIn = true;
	return true;
}
pls::PlatformState KickPlatform::save() const
{
	return {m_token, m_channelData};
}
pls::ILiveChannels KickPlatform::getChannels() const
{
	return m_channels;
}
pls::ILiveChannelPtr KickPlatform::getChannelById(const QString &id) const
{
	for (const auto &c : m_channels)
		if (c && c->id() == id)
			return c;
	return {};
}
bool KickPlatform::needsLogin(pls::PlatformLoginSource source) const
{
	return source == pls::PlatformLoginSource::User && !m_loggedIn;
}
void KickPlatform::prepareFrontendExit()
{
	if (m_chat)
		m_chat->remove();
}
void KickPlatform::deactivateAppliedData()
{
	const auto loginDialog = m_loginDialog;
	m_loginDialog.clear();
	if (loginDialog)
		loginDialog->reject();
	++m_generation;
	if (m_chat)
		m_chat->remove();
	m_channels.clear();
	m_channelData.clear();
	m_token = {};
	m_loggedIn = false;
	finishTokenRefresh(false);
	const auto refreshCancellations = std::exchange(m_channelRefreshCancellations, QHash<quint64, std::function<void()>>{});
	for (const auto &cancel : refreshCancellations)
		if (cancel)
			cancel();
	const auto prepareWaiters = std::exchange(m_prepareWaiters, QHash<quint64, std::function<void(QString, QString)>>{});
	for (const auto &waiter : prepareWaiters)
		if (waiter)
			waiter({}, {});
	const auto liveInfoUpdateCancellations = std::exchange(m_liveInfoUpdateCancellations, QHash<quint64, std::function<void()>>{});
	for (const auto &cancel : liveInfoUpdateCancellations)
		if (cancel)
			cancel();
	const auto liveInfoRefreshCancellations = std::exchange(m_liveInfoRefreshCancellations, QHash<quint64, std::function<void(KickLiveInfoResult)>>{});
	for (const auto &cancel : liveInfoRefreshCancellations)
		if (cancel)
			cancel({false, false, {}});
}
void KickPlatform::commitChannels(const QList<pls::PlatformChannelData> &data)
{
	m_channelData = data;
	m_channels.clear();
	const auto weak = weak_from_this();
	for (const auto &channel : data)
		m_channels.append(std::make_shared<KickChannel>(weak, channel));
	const QString slug = m_channelData.size() == 1 ? m_channelData.first().raw.value(QStringLiteral("slug")).toString().trimmed() : QString{};
	if (!slug.isEmpty() && m_chat)
		m_chat->show(slug);
	else if (m_chat)
		m_chat->remove();
}
void KickPlatform::refreshChannels(std::function<void(const pls::ILiveChannels &)> &&ok, std::function<void(const pls::PlatformError &)> &&failed)
{
	const auto weak = weak_from_this();
	const quint64 refreshId = ++m_nextChannelRefreshId;
	const auto completed = std::make_shared<bool>(false);
	const auto finish = [weak, refreshId, completed, ok = std::move(ok), failed = std::move(failed)](const pls::ILiveChannels *channels, const pls::PlatformError *error) {
		if (*completed)
			return;
		*completed = true;
		if (const auto self = weak.lock())
			self->m_channelRefreshCancellations.remove(refreshId);
		if (error) {
			if (failed)
				failed(*error);
		} else if (channels && ok) {
			ok(*channels);
		}
	};
	const auto cancel = [finish]() {
		const pls::PlatformError error{pls::PlatformError::Type::Other, moduleText("Kick.Login.SessionChanged", "KICK session changed."), true};
		finish(nullptr, &error);
	};
	m_channelRefreshCancellations.insert(refreshId, cancel);
	const quint64 generation = m_generation;
	auto load = [weak, generation, finish, cancel](bool success, bool tokenExpired, const KickApiError &refreshError) mutable {
		auto self = weak.lock();
		if (!self || generation != self->m_generation) {
			cancel();
			return;
		}
		if (!success) {
			const auto error = makeError(refreshError, tokenExpired, "Kick.Channel.RefreshFailed", "Failed to refresh KICK channel data.", true);
			self->showServerErrorForCurrentRefresh(refreshError, generation);
			finish(nullptr, &error);
			return;
		}
		self->m_api->users(
			self->accessToken(),
			[weak, generation, finish, cancel](const QJsonObject &users) mutable {
				auto p = weak.lock();
				if (!p || generation != p->m_generation) {
					cancel();
					return;
				}
				const auto userRows = users.value(QStringLiteral("data")).toArray();
				const auto user = userRows.isEmpty() ? QJsonObject{} : userRows.at(0).toObject();
				QString id = user.value(QStringLiteral("user_id")).toVariant().toString();
				if (id.isEmpty()) {
					const auto error = makeError(KickApiError{0, QNetworkReply::NoError, QStringLiteral("users"), QStringLiteral("KICK user profile was empty.")}, false,
								     "Kick.Channel.RefreshFailed", "Failed to refresh KICK channel data.");
					finish(nullptr, &error);
					return;
				}
				p->m_api->channels(
					p->accessToken(), id,
					[weak, generation, users, finish](const QJsonObject &json) mutable {
						auto self = weak.lock();
						if (!self || generation != self->m_generation) {
							const pls::PlatformError error{pls::PlatformError::Type::Other, moduleText("Kick.Login.SessionChanged", "KICK session changed."), true};
							finish(nullptr, &error);
							return;
						}
						auto parsed = parseKickChannels(users, json);
						if (parsed.isEmpty()) {
							const auto error =
								makeError(KickApiError{0, QNetworkReply::NoError, QStringLiteral("channels"), QStringLiteral("KICK channel data was empty.")}, false,
									  "Kick.Channel.RefreshFailed", "Failed to refresh KICK channel data.");
							finish(nullptr, &error);
							return;
						}
						self->commitChannels(parsed);
						finish(&self->m_channels, nullptr);
					},
					[weak, generation, finish, cancel](const KickApiError &e) {
						const auto self = weak.lock();
						if (!self || self->m_generation != generation) {
							cancel();
							return;
						}
						const auto error = makeError(e, isTokenExpiredError(e), "Kick.Channel.RefreshFailed", "Failed to refresh KICK channel data.", true);
						self->showServerErrorForCurrentRefresh(e, generation);
						finish(nullptr, &error);
					});
			},
			[weak, generation, finish, cancel](const KickApiError &e) {
				const auto self = weak.lock();
				if (!self || self->m_generation != generation) {
					cancel();
					return;
				}
				const auto error = makeError(e, isTokenExpiredError(e), "Kick.Channel.RefreshFailed", "Failed to refresh KICK channel data.", true);
				self->showServerErrorForCurrentRefresh(e, generation);
				finish(nullptr, &error);
			});
	};
	if (m_token.value(QStringLiteral("expires_at_ms")).toVariant().toLongLong() <= QDateTime::currentMSecsSinceEpoch())
		refreshToken(std::move(load));
	else
		load(true, false, {});
}

void KickPlatform::refreshToken(std::function<void(bool, bool, const KickApiError &)> completed)
{
	if (completed)
		m_refreshWaiters.append(std::move(completed));
	if (m_refreshInFlight)
		return;
	const QString token = m_token.value(QStringLiteral("refresh_token")).toString();
	if (token.isEmpty()) {
		finishTokenRefresh(false, true);
		return;
	}
	m_refreshInFlight = true;
	const quint64 generation = m_generation;
	const auto weak = weak_from_this();
	m_api->refreshToken(
		token,
		[weak, token, generation](const QJsonObject &result) {
			auto self = weak.lock();
			if (!self || self->m_generation != generation)
				return;
			QJsonObject refreshed = result;
			if (refreshed.value(QStringLiteral("access_token")).toString().isEmpty()) {
				self->finishTokenRefresh(false, true);
				return;
			}
			if (!refreshed.contains(QStringLiteral("refresh_token")))
				refreshed.insert(QStringLiteral("refresh_token"), token);
			if (!refreshed.contains(QStringLiteral("token_type")))
				refreshed.insert(QStringLiteral("token_type"), self->m_token.value(QStringLiteral("token_type")));
			self->m_token = refreshed;
			const auto expiry = refreshed.value(QStringLiteral("expires_in")).toVariant().toLongLong();
			self->m_token.insert(QStringLiteral("expires_at_ms"), QDateTime::currentMSecsSinceEpoch() + qMax<qint64>(0, expiry - 300) * 1000);
			if (self->m_loggedIn && !self->m_channelData.isEmpty()) {
				if (const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard))
					dashboard->storePlatformState(self->id(), self->save());
			}
			self->finishTokenRefresh(true);
		},
		[weak, generation](const KickApiError &error) {
			const auto self = weak.lock();
			if (self && self->m_generation == generation)
				self->finishTokenRefresh(false, isTokenExpiredError(error), error);
		});
}

void KickPlatform::finishTokenRefresh(bool success, bool tokenExpired, const KickApiError &error)
{
	m_refreshInFlight = false;
	const auto waiters = std::exchange(m_refreshWaiters, QList<std::function<void(bool, bool, const KickApiError &)>>{});
	++m_refreshWaiterDispatchDepth; // Waiters are invoked synchronously; dedupe lasts through this dispatch only.
	const auto dispatchGuard = qScopeGuard([this] {
		if (--m_refreshWaiterDispatchDepth == 0) {
			m_tokenExpiredNotifiedSources.clear();
			m_serverErrorNotifiedDuringRefreshDispatch = false;
		}
	});
	for (const auto &waiter : waiters)
		if (waiter)
			waiter(success, tokenExpired, error);
}

void KickPlatform::showServerErrorForCurrentRefresh(const KickApiError &error, quint64 generation)
{
	if (error.status < 500 || error.status >= 600 || generation != m_generation)
		return;
	if (m_refreshWaiterDispatchDepth > 0) {
		if (m_serverErrorNotifiedDuringRefreshDispatch)
			return;
		m_serverErrorNotifiedDuringRefreshDispatch = true;
	}
	const auto weak = weak_from_this();
	showChannelRefreshServerError([weak, generation] {
		const auto platform = weak.lock();
		return platform && platform->m_generation == generation;
	});
}

void KickPlatform::notifyTokenExpired(pls::TokenExpiredSource source)
{
	const bool dispatchingRefreshWaiters = m_refreshWaiterDispatchDepth > 0;
	if (dispatchingRefreshWaiters && m_tokenExpiredNotifiedSources.find(source) != m_tokenExpiredNotifiedSources.end())
		return;
	if (const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard)) {
		if (dispatchingRefreshWaiters)
			m_tokenExpiredNotifiedSources.insert(source);
		dashboard->handlePlatformTokenExpired(id(), source);
	} else {
		PLS_WARN(kModuleName, "Could not handle KICK token expiration: channel dashboard is unavailable");
	}
}

void KickPlatform::notifyTokenExpiredIfCurrent(const std::weak_ptr<KickPlatform> &weak, quint64 generation, pls::TokenExpiredSource source)
{
	const auto self = weak.lock();
	if (!self || generation != self->m_generation)
		return;
	self->notifyTokenExpired(source);
}

void KickPlatform::prepareChannel(const QString &id, std::function<void(QString, QString)> completed)
{
	const auto weak = weak_from_this();
	const quint64 prepareId = ++m_nextPrepareId;
	m_prepareWaiters.insert(prepareId, std::move(completed));
	const auto finish = [weak, prepareId](QString url, QString key) {
		const auto self = weak.lock();
		if (!self)
			return;
		auto it = self->m_prepareWaiters.find(prepareId);
		if (it == self->m_prepareWaiters.end())
			return;
		auto completed = std::move(it.value());
		self->m_prepareWaiters.erase(it);
		if (completed)
			completed(std::move(url), std::move(key));
	};
	const quint64 generation = m_generation;
	auto fetch = [weak, generation, id, finish](bool success, bool tokenExpired, const KickApiError &refreshError) mutable {
		auto self = weak.lock();
		if (!self)
			return;
		if (generation != self->m_generation) {
			finish({}, {});
			return;
		}
		if (!success) {
			if (tokenExpired)
				notifyTokenExpiredIfCurrent(weak, generation, pls::TokenExpiredSource::ClickGoLive);
			else
				self->showServerErrorForCurrentRefresh(refreshError, generation);
			finish({}, {});
			return;
		}
		self->m_api->channels(
			self->accessToken(), id,
			[weak, generation, finish](const QJsonObject &result) mutable {
				auto self = weak.lock();
				if (!self || generation != self->m_generation) {
					finish({}, {});
					return;
				}
				const auto rows = result.value(QStringLiteral("data")).toArray();
				const auto row = rows.isEmpty() ? QJsonObject{} : rows.at(0).toObject();
				const auto stream = row.value(QStringLiteral("stream")).toObject();
				finish(stream.value(QStringLiteral("url")).toString(), stream.value(QStringLiteral("key")).toString());
			},
			[weak, generation, finish](const KickApiError &error) mutable {
				const auto self = weak.lock();
				if (!self || generation != self->m_generation) {
					finish({}, {});
					return;
				}
				if (isTokenExpiredError(error))
					notifyTokenExpiredIfCurrent(weak, generation, pls::TokenExpiredSource::ClickGoLive);
				else
					self->showServerErrorForCurrentRefresh(error, generation);
				finish({}, {});
			});
	};
	if (m_token.value(QStringLiteral("expires_at_ms")).toVariant().toLongLong() <= QDateTime::currentMSecsSinceEpoch())
		refreshToken(std::move(fetch));
	else
		fetch(true, false, {});
}
void KickPlatform::searchCategories(const QString &query, std::function<void(QList<KickCategory>, KickLiveInfoResult)> completed)
{
	const auto weak = weak_from_this();
	const quint64 generation = m_generation;
	auto search = [weak, generation, query, completed](bool tokenReady, bool tokenExpired, const KickApiError &) {
		auto self = weak.lock();
		if (!self || generation != self->m_generation) {
			if (completed)
				completed({}, {false, false, {}});
			return;
		}
		if (!tokenReady) {
			if (completed)
				completed({}, {false, tokenExpired, tokenExpiredOrMessage(tokenExpired, "Kick.LiveInfo.CategoryNetworkError", "A network error occurred.")});
			return;
		}
		self->m_api->categories(
			self->accessToken(), query,
			[completed](const QJsonObject &result) {
				QList<KickCategory> categories;
				for (const auto &value : result.value(QStringLiteral("data")).toArray()) {
					const auto object = value.toObject();
					KickCategory category;
					category.id = object.value(QStringLiteral("id")).toVariant().toString();
					category.name = object.value(QStringLiteral("name")).toString();
					category.thumbnailUrl = object.value(QStringLiteral("thumbnail")).toString();
					if (!category.id.isEmpty() && !category.name.isEmpty())
						categories.append(std::move(category));
				}
				if (completed)
					completed(std::move(categories), {true, false, {}});
			},
			[completed](const KickApiError &error) {
				const bool tokenExpired = isTokenExpiredError(error);
				if (completed)
					completed({}, {false, tokenExpired, liveInfoErrorMessage(error, "Kick.LiveInfo.CategorySearchFailed", "Failed to search KICK categories.")});
			});
	};
	if (m_token.value(QStringLiteral("expires_at_ms")).toVariant().toLongLong() <= QDateTime::currentMSecsSinceEpoch())
		refreshToken(std::move(search));
	else
		search(true, false, {});
}

void KickPlatform::updateLiveInfo(const QString &id, const QString &title, const QString &categoryId, const QString &categoryName, const QString &thumbnailUrl,
				  std::function<void(KickLiveInfoResult)> completed)
{
	const auto weak = weak_from_this();
	const quint64 updateId = ++m_nextLiveInfoUpdateId;
	const auto completionCalled = std::make_shared<bool>(false);
	auto finish = [weak, updateId, completionCalled, completed = std::move(completed)](KickLiveInfoResult result) mutable {
		if (std::exchange(*completionCalled, true))
			return;
		if (const auto self = weak.lock())
			self->m_liveInfoUpdateCancellations.remove(updateId);
		if (completed)
			completed(std::move(result));
	};
	m_liveInfoUpdateCancellations.insert(updateId, [finish]() mutable { finish({false, false, {}}); });
	const quint64 generation = m_generation;
	auto update = [weak, generation, id, title, categoryId, categoryName, thumbnailUrl, finish](bool tokenReady, bool tokenExpired, const KickApiError &) mutable {
		auto self = weak.lock();
		if (!self) {
			finish({false, false, {}});
			return;
		}
		if (generation != self->m_generation) {
			finish({false, false, {}});
			return;
		}
		if (!tokenReady || !KickChannel::isUsableCategory(categoryId, categoryName)) {
			if (!tokenReady) {
				finish({false, tokenExpired, tokenExpiredOrMessage(tokenExpired, "Kick.LiveInfo.ServiceUnavailable", "KICK is temporarily unavailable. Please try again later.")});
				return;
			}
			finish({false, false, moduleText("Kick.LiveInfo.CategoryRequired", "Select a game or category from the search results.")});
			return;
		}
		const int categoryIdValue = categoryId.toInt();
		self->m_api->updateChannel(
			self->accessToken(), title, categoryId,
			[weak, generation, id, title, categoryId, categoryName, categoryIdValue, thumbnailUrl, finish](const QJsonObject &) mutable {
				auto platform = weak.lock();
				if (!platform || generation != platform->m_generation) {
					finish({false, false, {}});
					return;
				}
				const auto pendingRefreshes = std::exchange(platform->m_liveInfoRefreshCancellations, QHash<quint64, std::function<void(KickLiveInfoResult)>>{});
				for (const auto &cancel : pendingRefreshes)
					if (cancel)
						cancel({false, false, {}});
				if (auto channel = std::dynamic_pointer_cast<KickChannel>(platform->getChannelById(id)))
					channel->setLiveInfo(title, categoryId, categoryName, thumbnailUrl);
				for (auto &data : platform->m_channelData) {
					if (data.id != id)
						continue;
					data.raw.insert(QStringLiteral("stream_title"), KickChannel::truncateTitle(title));
					QJsonObject category{{QStringLiteral("id"), categoryIdValue}, {QStringLiteral("name"), categoryName}};
					if (!thumbnailUrl.isEmpty())
						category.insert(QStringLiteral("thumbnail"), thumbnailUrl);
					data.raw.insert(QStringLiteral("category"), category);
				}
				finish({true, false, {}});
			},
			[finish](const KickApiError &error) mutable {
				const bool tokenExpired = isTokenExpiredError(error);
				finish({false, tokenExpired, liveInfoErrorMessage(error, "Kick.LiveInfo.UpdateFailed", "Failed to update KICK live information.")});
			});
	};
	if (m_token.value(QStringLiteral("expires_at_ms")).toVariant().toLongLong() <= QDateTime::currentMSecsSinceEpoch())
		refreshToken(std::move(update));
	else
		update(true, false, {});
}

void KickPlatform::refreshLiveInfo(const QString &id, std::function<void(KickLiveInfoResult)> completed)
{
	const auto weak = weak_from_this();
	const quint64 requestId = ++m_nextLiveInfoRefreshId;
	const auto completionCalled = std::make_shared<bool>(false);
	auto finish = [weak, requestId, completionCalled, completed = std::move(completed)](KickLiveInfoResult result) mutable {
		if (std::exchange(*completionCalled, true))
			return;
		if (const auto self = weak.lock())
			self->m_liveInfoRefreshCancellations.remove(requestId);
		if (completed)
			completed(std::move(result));
	};
	m_liveInfoRefreshCancellations.insert(requestId, finish);
	const quint64 generation = m_generation;
	auto fetch = [weak, generation, id, completionCalled, finish](bool tokenReady, bool tokenExpired, const KickApiError &) mutable {
		if (*completionCalled)
			return;
		auto self = weak.lock();
		if (!self || generation != self->m_generation) {
			finish({false, false, {}});
			return;
		}
		if (!tokenReady) {
			PLS_WARN(kModuleName, "Failed to refresh KICK live info because token refresh failed");
			finish({false, tokenExpired, tokenExpiredOrMessage(tokenExpired, "Kick.LiveInfo.ServiceUnavailable", "KICK is temporarily unavailable. Please try again later.")});
			return;
		}
		self->m_api->channels(
			self->accessToken(), id,
			[weak, generation, id, completionCalled, finish](const QJsonObject &response) mutable {
				auto platform = weak.lock();
				if (*completionCalled)
					return;
				if (!platform || generation != platform->m_generation) {
					finish({false, false, {}});
					return;
				}
				const auto rows = response.value(QStringLiteral("data")).toArray();
				if (rows.isEmpty()) {
					PLS_WARN(kModuleName, "KICK live info refresh returned no channel data");
					finish({false, false, moduleText("Kick.LiveInfo.UpdateFailed", "Failed to update KICK live information.")});
					return;
				}
				const auto raw = rows.first().toObject();
				const QString title = raw.value(QStringLiteral("stream_title")).toString();
				const auto category = raw.value(QStringLiteral("category")).toObject();
				const QString categoryId = category.value(QStringLiteral("id")).toVariant().toString();
				const QString categoryName = category.value(QStringLiteral("name")).toString();
				const bool validCategory = KickChannel::isUsableCategory(categoryId, categoryName);
				if (auto channel = std::dynamic_pointer_cast<KickChannel>(platform->getChannelById(id))) {
					if (!title.trimmed().isEmpty())
						channel->setTitle(title);
					if (validCategory)
						channel->setLiveInfo(channel->getTitle(), categoryId, categoryName, category.value(QStringLiteral("thumbnail")).toString());
				}
				for (auto &data : platform->m_channelData) {
					if (data.id != id)
						continue;
					if (!title.trimmed().isEmpty())
						data.raw.insert(QStringLiteral("stream_title"), KickChannel::truncateTitle(title));
					if (validCategory)
						data.raw.insert(QStringLiteral("category"), category);
				}
				finish({true, false, {}});
			},
			[completionCalled, finish](const KickApiError &error) mutable {
				if (!*completionCalled) {
					PLS_WARN(kModuleName, "Failed to refresh KICK live info (HTTP %d, network error %d)", error.status, static_cast<int>(error.networkError));
					const bool tokenExpired = isTokenExpiredError(error);
					finish({false, tokenExpired, liveInfoErrorMessage(error, "Kick.LiveInfo.UpdateFailed", "Failed to refresh KICK live information.")});
				}
			});
	};
	if (m_token.value(QStringLiteral("expires_at_ms")).toVariant().toLongLong() <= QDateTime::currentMSecsSinceEpoch())
		refreshToken(std::move(fetch));
	else
		fetch(true, false, {});
}
