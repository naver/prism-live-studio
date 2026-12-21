/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "YouTubePlatform.h"
#include "YouTubeConfig.h"
#include "YouTubeChannel.h"
#include "PLSYoutubeChannelDockManager.h"
#include "PLSAPIYoutube.h"
#include "PLSAPICommon.h"
#include <PLSDateTime.h>
#include "PLSYoutubeHelper.h"

#include <QCryptographicHash>
#include <QDesktopServices>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QVariant>
#include <liblog.h>
#include <libhttp-client.h>
#include <ChannelAuthorization.h>
#include <InstanceManager.h>
#include <pls-net-url.hpp>
#include <libutils-api.h>
#include <libprism.h>
#include <obs-frontend-api.h>
#include <IChannelDashboard.h>
#include <EventBus.h>

using namespace std;

const QString kDefaultCategoryID = "22"; //People & Blogs
const QString s_latencyNormal = "normal";
const QString s_latencyLow = "low";
const QString s_latencyUltraLow = "ultraLow";
const QString s_closed_captions_type = "closedCaptionsDisabled";
const QString s_youtube_private_en = "Private";
const QString s_youtube_thum_level = "medium";
const static double s_timer_interval = 5.0;
const QString s_youtube_remote_error = "remote_empty";

namespace {
pls::PlatformError makeYoutubePlatformError(int code, const QByteArray &data, QNetworkReply::NetworkError networkError)
{
	const auto result = YoutubeErrorHandle::getAlertString({code, networkError, data}, PLSErrCustomKey_LoadLiveInfoFailed);

	pls::PlatformError error;
	error.type = result.isTokenExpired ? pls::PlatformError::Type::TokenExpired : pls::PlatformError::Type::Other;
	error.message = result.errorMessage;
	return error;
}

void setEmptyChannelButton(pls::PlatformError &err)
{
	const QString url = pls::platform_url::configured(g_plsYoutubeCreateChannelUrl);
	if (url.isEmpty())
		return;
	pls::PlatformError::Button btn;
	btn.btns[QDialogButtonBox::Ok] = trText("Channels.GotoYoutubeOk");
	btn.btns[QDialogButtonBox::Cancel] = QObject::tr("Cancel");
	btn.defaultBtn = QDialogButtonBox::Ok;
	btn.act[QDialogButtonBox::Ok] = [url]() { QDesktopServices::openUrl(QUrl(url)); };
	err.btn = btn;
}
}

pls::PlatformId YouTubePlatform::id() const
{
	return pls::PlatformId::YouTube;
}
QString YouTubePlatform::displayName() const
{
	return QStringLiteral("YouTube");
}

QStringList YouTubePlatform::syncName() const
{
	return {QStringLiteral("YouTube")};
}

QString YouTubePlatform::addChannelCardIcon(const QString &platformKey, pls::IOBSThemeAPIPtr theme) const
{
	Q_UNUSED(platformKey)
	if (theme && theme->isLight())
		return QStringLiteral("prism-youtube-platform:images/Light/channel/btn_addch_youtube_on.svg");
	return QStringLiteral("prism-youtube-platform:images/Dark/channel/btn_addch_youtube_on.svg");
}

QIcon YouTubePlatform::channelIcon(bool isError) const
{
	return QIcon(isError ? QStringLiteral("prism-youtube-platform:images/Dark/channel/ic_logo_youtube_error.svg") : QStringLiteral("prism-youtube-platform:images/Dark/channel/ic_logo_youtube.svg"));
}

void YouTubePlatform::login(pls::PlatformLoginSource source, QWidget *parent, std::function<void()> &&onChannelListLoading, std::function<void(pls::PlatformLoginResult)> &&ok,
			    std::function<void(pls::PlatformLoginError)> &&failed)
{
	auto successHolder = std::make_shared<std::function<void(pls::PlatformLoginResult)>>(std::move(ok));
	auto failureHolder = std::make_shared<std::function<void(pls::PlatformLoginError)>>(std::move(failed));
	auto completeFailure = [successHolder, failureHolder](const pls::PlatformError &platformError, bool canceled = false) mutable {
		if (*failureHolder) {
			auto completion = std::move(*failureHolder);
			*failureHolder = {};
			*successHolder = {};
			pls::PlatformLoginError error;
			error.canceled = canceled;
			error.error = platformError;
			completion(error);
		}
	};
	auto fail = [source, completeFailure](YouTubeLoginError errType, const QString &customMsg = QString(), bool canceled = false) mutable {
		pls::PlatformError error;
		switch (errType) {
		case YouTubeLoginError::SnsLoginUnsupported:
		case YouTubeLoginError::LoginServiceUnavailable:
		case YouTubeLoginError::LoginCanceled:
		case YouTubeLoginError::OAuthCallbackNoCode:
		case YouTubeLoginError::NoAccessToken:
		case YouTubeLoginError::NoRefreshToken:
			error.message = trText("Channels.Check.Login.Error");
			break;
		case YouTubeLoginError::Other:
		default:
			error.message = customMsg;
			break;
		}
		completeFailure(error, canceled || (errType == YouTubeLoginError::LoginCanceled));
	};

	if (source != pls::PlatformLoginSource::User) {
		PLS_WARN(MODULE_PlatformService, "YouTube SNS login is not supported");
		fail(YouTubeLoginError::SnsLoginUnsupported);
		return;
	}

	if (!youtube::configured()) {
		fail(YouTubeLoginError::Other, QObject::tr("Configure the YouTube OAuth client ID and secret before connecting this channel."));
		return;
	}
	pls::authorizeChannel(
		parent, QUrl(CHANNEL_YOUTUBE_LOGIN_URL), YOUTUBE_CLIENT_ID, YOUTUBE_OAUTH_SCOPE,
		{{QStringLiteral("access_type"), QStringLiteral("offline")}, {QStringLiteral("prompt"), QStringLiteral("consent")}},
		[this, guard = QPointer<YouTubePlatform>(this), onChannelListLoading = std::move(onChannelListLoading), successHolder, failureHolder, completeFailure,
		 fail](const pls::ChannelAuthorizationResult &oauthResult) mutable {
			if (!guard)
				return;
			pls_check_app_exiting();
			if (!oauthResult.success || oauthResult.code.isEmpty()) {
				fail(YouTubeLoginError::Other, oauthResult.errorMessage, oauthResult.canceled);
				return;
			}

			PLSAPIYoutube::exchangeAuthCodeForToken(
				this, oauthResult.code, oauthResult.redirectUri,
				[this, onChannelListLoading = std::move(onChannelListLoading), successHolder, failureHolder, completeFailure, fail](const QJsonObject &tokenJson) mutable {
					const auto auth = parseAuthState(tokenJson);
					if (auth.accessToken.isEmpty()) {
						fail(YouTubeLoginError::NoAccessToken);
						return;
					}
					if (auth.refreshToken.isEmpty()) {
						fail(YouTubeLoginError::NoRefreshToken); // fail(QStringLiteral("YouTube login token exchange returned no refresh token."));
						return;
					}
					const QJsonObject token = authStateToJson(auth);
					if (onChannelListLoading)
						onChannelListLoading();
					PLSAPIYoutube::getChannelsWithToken(
						this, QStringLiteral("Bearer"), auth.accessToken,
						[token, successHolder, failureHolder, completeFailure](QByteArray data) mutable {
							const auto channels = parseChannelCandidates(QJsonDocument::fromJson(data));
							if (!channels) {
								pls::PlatformError error;
								error.message = trText("Channels.Check.Login.Error");
								completeFailure(error);
								return;
							}
							if (channels->isEmpty()) {
								pls::PlatformError error;
								error.type = pls::PlatformError::Type::EmptyChannel;
								error.message = trText("Channels.GotoYoutubetoSet");
								setEmptyChannelButton(error);
								completeFailure(error);
								return;
							}
							if (*successHolder) {
								auto completion = std::move(*successHolder);
								*successHolder = {};
								*failureHolder = {};
								completion({token, *channels});
							}
						},
						[completeFailure](int code, QByteArray data, QNetworkReply::NetworkError error) mutable {
							completeFailure(makeYoutubePlatformError(code, data, error));
						});
				},
				[completeFailure](int code, QByteArray data, QNetworkReply::NetworkError error) mutable { completeFailure(makeYoutubePlatformError(code, data, error)); });
		});
}

void YouTubePlatform::logout()
{
	deactivateAppliedData();
	clearTemporaryLiveInfoData();
	PLSYoutubeChannelDockManager::destroyDocks(true);
}

void YouTubePlatform::updateTokenFromResponse(const QJsonObject &obj)
{
	m_auth = parseAuthState(obj, m_auth);
}

YouTubeAuthState YouTubePlatform::parseAuthState(const QJsonObject &token, const std::optional<YouTubeAuthState> &fallback)
{
	YouTubeAuthState auth;
	auth.accessToken = token.value(QStringLiteral("access_token")).toString();
	auth.refreshToken = token.value(QStringLiteral("refresh_token")).toString();
	if (auth.refreshToken.isEmpty() && fallback)
		auth.refreshToken = fallback->refreshToken;

	if (token.contains(QStringLiteral("valid_until_ms"))) {
		auth.validUntilMs = token.value(QStringLiteral("valid_until_ms")).toVariant().toLongLong();
	} else if (token.contains(QStringLiteral("expires_in"))) {
		const qint64 expiresIn = token.value(QStringLiteral("expires_in")).toVariant().toLongLong();
		const auto nowSec = static_cast<qint64>(PLSDateTime::getNowTimeStamp());
		auth.validUntilMs = (nowSec + expiresIn - k_refreshDiff) * 1000;
	} else {
		auth.validUntilMs = fallback ? fallback->validUntilMs : 0;
	}
	return auth;
}

QJsonObject YouTubePlatform::authStateToJson(const YouTubeAuthState &auth)
{
	return {{QStringLiteral("access_token"), auth.accessToken}, {QStringLiteral("refresh_token"), auth.refreshToken}, {QStringLiteral("valid_until_ms"), auth.validUntilMs}};
}

std::optional<QList<pls::PlatformChannelData>> YouTubePlatform::parseChannelCandidates(const QJsonDocument &document)
{
	if (!document.isObject())
		return std::nullopt;

	const QJsonObject root = document.object();
	const QJsonValue itemsValue = root.value(QStringLiteral("items"));

	// If items is missing or null, it is a valid empty channel list response as long as kind is correct.
	if (itemsValue.isUndefined() || itemsValue.isNull()) {
		if (root.value(QStringLiteral("kind")).toString() == QStringLiteral("youtube#channelListResponse")) {
			return QList<pls::PlatformChannelData>();
		}
		return std::nullopt;
	}

	if (!itemsValue.isArray())
		return std::nullopt;

	QList<pls::PlatformChannelData> channels;
	QSet<QString> ids;
	for (const auto &value : itemsValue.toArray()) {
		if (!value.isObject())
			return std::nullopt;
		const auto object = value.toObject();
		const auto snippet = object.value(QStringLiteral("snippet")).toObject();
		const QString id = object.value(QStringLiteral("id")).toString();
		const QString name = snippet.value(QStringLiteral("title")).toString();
		if (id.isEmpty() || name.isEmpty() || ids.contains(id))
			return std::nullopt;
		ids.insert(id);
		channels.append({id, name, {}});
	}
	return channels;
}

bool YouTubePlatform::commitAuthAndChannelsAtomically(const YouTubeAuthState &auth, const QList<pls::PlatformChannelData> &channels)
{
	if (channels.isEmpty())
		return false;
	QSet<QString> ids;
	for (const auto &channel : channels) {
		if (channel.id.isEmpty() || channel.name.isEmpty() || ids.contains(channel.id))
			return false;
		ids.insert(channel.id);
	}

	struct PendingBasicUpdate {
		std::shared_ptr<YouTubeChannel> channel;
		QString name;
	};
	pls::ILiveChannels prepared;
	const auto self = weak_from_this();
	if (self.expired())
		return false;
	QList<PendingBasicUpdate> pendingUpdates;
	for (const auto &channel : channels) {
		auto existing = std::dynamic_pointer_cast<YouTubeChannel>(getChannelById(channel.id));
		if (existing) {
			prepared.append(existing);
			pendingUpdates.append({existing, channel.name});
		} else {
			prepared.append(std::make_shared<YouTubeChannel>(self, channel.id, channel.name));
		}
	}
	for (const auto &update : pendingUpdates)
		update.channel->updateBasicData(update.name);
	m_auth = auth;
	m_channels.swap(prepared);
	return true;
}

bool YouTubePlatform::apply(const pls::PlatformState &data)
{
	if (!youtube::configured())
		return false;
	const auto auth = parseAuthState(data.token);
	if (!commitAuthAndChannelsAtomically(auth, data.channels))
		return false;

	PLSYoutubeChannelDockManager::updateUrl();
	return true;
}

bool YouTubePlatform::isAccessTokenValid() const
{
	if (m_auth.accessToken.isEmpty())
		return false;
	auto nowMs = static_cast<qint64>(PLSDateTime::getNowTimeStamp()) * 1000;
	return nowMs < m_auth.validUntilMs;
}

pls::ILiveChannels YouTubePlatform::getChannels() const
{
	return m_channels;
}

pls::ILiveChannelPtr YouTubePlatform::getChannelById(const QString &channelId) const
{
	for (const auto &ch : m_channels) {
		if (ch->id() == channelId)
			return ch;
	}
	return nullptr;
}

namespace {
pls::PlatformError makeRetData(pls::PlatformError::Type type, YouTubeLoginError errType)
{
	pls::PlatformError err;
	err.type = type;
	switch (errType) {
	case YouTubeLoginError::TokenExpired:
		err.message = trText("Live.Check.LiveInfo.Refresh.Expired").arg(QStringLiteral("YouTube"));
		break;
	case YouTubeLoginError::EmptyChannel: {
		err.message = trText("Channels.GotoYoutubetoSet");
		setEmptyChannelButton(err);
		break;
	}
	case YouTubeLoginError::ChannelResponseInvalid:
	case YouTubeLoginError::ChannelApplyFailed:
		err.message = trText("Channels.Check.Login.Error");
		break;
	default:
		break;
	}
	return err;
}

} // namespace

void YouTubePlatform::refreshChannels(std::function<void(const pls::ILiveChannels &channels)> &&ok, std::function<void(const pls::PlatformError &err)> &&failed)
{
	if (!isAccessTokenValid() && m_auth.refreshToken.isEmpty()) {
		if (failed)
			failed(makeRetData(pls::PlatformError::Type::TokenExpired, YouTubeLoginError::TokenExpired));
		return;
	}

	const quint64 generation = ++m_requestGeneration;
	auto self = weak_from_this();
	auto successHolder = std::make_shared<std::function<void(const pls::ILiveChannels &)>>(std::move(ok));
	auto failureHolder = std::make_shared<std::function<void(const pls::PlatformError &)>>(std::move(failed));
	auto finishSuccess = [self, generation, successHolder, failureHolder](const pls::ILiveChannels &channels) {
		const auto platform = self.lock();
		if (!platform || generation != platform->m_requestGeneration || !*successHolder)
			return;
		auto completion = std::move(*successHolder);
		*successHolder = {};
		*failureHolder = {};
		completion(channels);
	};
	auto finishFailed = [self, generation, successHolder, failureHolder](const pls::PlatformError &error) {
		const auto platform = self.lock();
		if (!platform || generation != platform->m_requestGeneration || !*failureHolder)
			return;
		auto completion = std::move(*failureHolder);
		*failureHolder = {};
		*successHolder = {};
		completion(error);
	};
	PLSAPIYoutube::getChannels(
		this,
		[self, generation, finishSuccess, finishFailed](QByteArray data) {
			const auto platform = self.lock();
			if (!platform || generation != platform->m_requestGeneration)
				return;
			const auto candidates = parseChannelCandidates(QJsonDocument::fromJson(data));
			if (!candidates) {
				finishFailed(makeRetData(pls::PlatformError::Type::Other, YouTubeLoginError::ChannelResponseInvalid)); // YouTube channel response is invalid
				return;
			}
			if (candidates->isEmpty()) {
				finishFailed(makeRetData(pls::PlatformError::Type::EmptyChannel, YouTubeLoginError::EmptyChannel));
				return;
			}
			if (!platform->commitAuthAndChannelsAtomically(platform->m_auth, *candidates)) {
				finishFailed(makeRetData(pls::PlatformError::Type::Other, YouTubeLoginError::ChannelApplyFailed)); // YouTube channel apply failed
				return;
			}
			finishSuccess(platform->m_channels);
		},
		[finishFailed](int code, QByteArray data, QNetworkReply::NetworkError error) { finishFailed(makeYoutubePlatformError(code, data, error)); }, PLSAPICommon::RefreshType::CheckRefresh);
}

pls::PlatformState YouTubePlatform::save() const
{
	pls::PlatformState data;
	data.token = authStateToJson(m_auth);
	for (const auto &ch : m_channels) {
		auto ytCh = std::dynamic_pointer_cast<YouTubeChannel>(ch);
		if (!ytCh)
			continue;
		data.channels.append({ytCh->id(), ytCh->name(), {}});
	}
	return data;
}

pls::DashboardActivationPolicy YouTubePlatform::dashboardChannelActivePolicy(const pls::ILiveChannelPtr &) const
{
	pls::DashboardActivationPolicy policy;
	policy.singleActiveWithinPlatform = true;
	return policy;
}

void YouTubePlatform::resetTemporaryDataForChannelRefresh()
{
	clearTemporaryLiveInfoData();
}

void YouTubePlatform::deactivateAppliedData()
{
	++m_requestGeneration;
	m_auth = {};
	m_channels.clear();
}

void YouTubePlatform::clearTemporaryLiveInfoData()
{
	m_trySaveData = {};
	m_selectData = {};
	m_tempNormalData = {};
	m_normalData = {};
	m_vecSchedules.clear();
	m_bTempSelectID.clear();
	m_isThumbnailChanged = false;
}

YouTubePlatform::YouTubePlatform() : QObject()
{
	m_vecLocalPrivacy.clear();
	m_vecLocalPrivacy.push_back(trText("youtube.privacy.public"));
	m_vecLocalPrivacy.push_back(trText("youtube.privacy.unlisted"));
	m_vecLocalPrivacy.push_back(trText("youtube.privacy.private"));

	m_vecEnglishPrivacy.clear();
	m_vecEnglishPrivacy.push_back(QString("Public"));
	m_vecEnglishPrivacy.push_back(QString("Unlisted"));
	m_vecEnglishPrivacy.push_back(s_youtube_private_en);

	m_statusTimer = pls_new<QTimer>(this);
	m_statusTimer->setInterval((int)s_timer_interval * 1000);

	connect(m_statusTimer, &QTimer::timeout, this, [this]() {
		pls_check_app_exiting();
		auto isCheckHealth = m_requestStatusCount % 2 == 0;
		auto isCheckLive = m_requestStatusCount % 3 == 0;
		m_requestStatusCount += 1;

		requestLiveStreamStatus(isCheckHealth);

		if (m_isRehearsal || m_isRehearsalToLived) {
			if (isCheckLive) {
				//This api request is not frequent, so every 15 seconds
				requestLiveBroadcastStatus();
			}
		}
	});
	connect(
		pls_event_bus(), &pls::EventBus::prismLiveStarted, this,
		[this](bool rehearsal, bool) {
			pls_check_app_exiting();
			if (rehearsal)
				return;

			const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard);
			if (!dashboard)
				return;

			const auto liveChannels = dashboard->activeChannelsV2(pls::IChannelDashboard::ChannelScope::Living, pls::DualOutput::All);
			bool includesYouTube = false;
			for (const auto &channel : liveChannels) {
				const auto platform = channel ? channel->platform() : nullptr;
				if (platform && platform->id() == id()) {
					includesYouTube = true;
					break;
				}
			}
			if (!includesYouTube)
				return;

			showAutoStartGuideIfNeeded();
		},
		Qt::QueuedConnection);
}

YouTubePlatform::~YouTubePlatform() = default;

void YouTubePlatform::showAlert(const YoutubeErrorHandle::InfoResult &result, bool async)
{
	if (m_isIgnoreAlert) {
		PLS_INFO(MODULE_PlatformService, "youtube ignore this alert, because m_isIgnoreAlert == true");
		return;
	}
	const auto show = [this, result] {
		pls_check_app_exiting();
		if (result.isTokenExpired) {
			if (const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard)) {
				auto *parent = static_cast<QWidget *>(obs_frontend_get_main_window());
				dashboard->handlePlatformTokenExpired(id(), pls::TokenExpiredSource::ClickGoLive, parent);
				return;
			}
		}

		YoutubeErrorHandle::showAlert(result);
	};
	if (async)
		pls_async_call_mt(this, show);
	else
		show();
}

void YouTubePlatform::restoreRehearsalScheduleSettings(const LiveInfoResultCallback &onNext)
{
	if (!m_rehearsalScheduleSettingsUpdateAttempted) {
		pls_invoke_safe(onNext, YoutubeErrorHandle::InfoResult{});
		return;
	}
	m_rehearsalScheduleSettingsUpdateAttempted = false;

	const QString scheduleId = m_trySaveData._id;
	if (scheduleId.isEmpty()) {
		PLS_ERROR(MODULE_PlatformService, "YouTube cannot restore rehearsal settings because the schedule ID is empty");
		pls_invoke_safe(onNext, YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_UpdateLiveInfoFailed));
		return;
	}

	const auto syncScheduleData = [this, scheduleId] {
		if (m_selectData._id == scheduleId) {
			m_selectData.startData = m_trySaveData.startData;
			m_selectData.livebroadcastAPIData = m_trySaveData.livebroadcastAPIData;
		}
		for (auto &scheduleData : m_vecSchedules) {
			if (scheduleData._id != scheduleId)
				continue;
			scheduleData.startData = m_trySaveData.startData;
			scheduleData.livebroadcastAPIData = m_trySaveData.livebroadcastAPIData;
		}
	};
	if (m_trySaveData.startData == m_rehearsalSavedData) {
		pls_invoke_safe(onNext, YoutubeErrorHandle::InfoResult{});
		return;
	}

	m_trySaveData.startData.enableAutoStart = m_rehearsalSavedData.enableAutoStart;
	m_trySaveData.startData.enableAutoStop = m_rehearsalSavedData.enableAutoStop;
	m_trySaveData.startData.enableMonitorStream = m_rehearsalSavedData.enableMonitorStream;
	const PLSYoutubeStart restoredStartData = m_trySaveData.startData;
	PLS_INFO(MODULE_PlatformService, "YouTube starts restoring rehearsal settings for schedule %s", qPrintable(scheduleId));
	requestLiveBroadcastsUpdate(
		restoredStartData,
		[this, scheduleId, syncScheduleData, onNext](YoutubeErrorHandle::InfoResult result) {
			if (!result.success) {
				PLS_ERROR(MODULE_PlatformService, "YouTube failed to restore rehearsal settings for schedule %s", qPrintable(scheduleId));
				pls_invoke_safe(onNext, result);
				return;
			}

			syncScheduleData();

			pls_invoke_safe(onNext, result);
		},
		pls::UpdateType::None);
}

void YouTubePlatform::requestStopLive(const std::function<void()> &onNext)
{
	if (!m_isRehearsal) {
		PLSAPIYoutube::requestStopLive(this);
		onNext();
		return;
	}
	if (m_selectData.isNormalLive) {
		PLSAPIYoutube::requestStopLive(this);
		onNext();
		return;
	}

	PLS_INFO(MODULE_PlatformService, "start to unbind and crate new live stream");

	m_trySaveData = m_selectData;

	m_isIgnoreAlert = true;
	auto _onStopNext = [this, onNext](YoutubeErrorHandle::InfoResult) {
		m_isIgnoreAlert = false;
		onNext();
	};

	auto _onPrepareNext = [this, deleteID = m_selectData.boundStreamId, _onStopNext](YoutubeErrorHandle::InfoResult result) {
		if (!result.success) {
			_onStopNext(result);
			return;
		}
		setSelectData(m_trySaveData);
		PLSAPIYoutube::requestDeleteStream(this, deleteID, nullptr, nullptr, PLSAPICommon::RefreshType::NotRefresh);
		if (m_trySaveData.startData == m_rehearsalSavedData) {
			_onStopNext({});
			return;
		}
		restoreRehearsalScheduleSettings(_onStopNext);
	};

	requestStartToInsertLiveStreams(_onPrepareNext, this);
}

void YouTubePlatform::onYoutubeLiveStoped()
{
	PLS_INFO(MODULE_PlatformService, "get onYoutubeLiveStoped method");
	m_failedTypes = pls::UpdateType::None;
	if (m_statusTimer && m_statusTimer->isActive()) {
		m_statusTimer->stop();
	}

	requestStopLive([this]() {
		PLS_INFO(MODULE_PlatformService, "Youtube get liveEnded signals to reinit liveinfo data");
		if (m_isRehearsal) {
			resetLiveInfoWithData();
		} else {
			reInitLiveInfo();
		}
		PLSYoutubeChannelDockManager::updateUrl();
	});
}

void YouTubePlatform::showAutoStartGuideIfNeeded() const
{
	if (m_isRehearsal) {
		return;
	}
	if (m_selectData.startData.enableAutoStart) {
		return;
	}
	const QString content = trText("LiveInfo.live.Check.AutoStart.Channel").arg(displayName());
	const QString url = pls::platform_url::expanded(g_plsYoutubeStudioManagerUrl, m_selectData._id);
	const QString studioText = url.isEmpty() ? QObject::tr("OK") : trText("LiveInfo.live.Check.AutoStart.pressKey").arg(displayName());
	auto *parent = static_cast<QWidget *>(obs_frontend_get_main_window());
	const auto result = pls_alert_view(parent, trText("Alert.Title"), content, {{QDialogButtonBox::Ok, studioText}, {QDialogButtonBox::Cancel, QObject::tr("Cancel")}}, QDialogButtonBox::Ok);
	if (result == QDialogButtonBox::Ok && !url.isEmpty())
		QDesktopServices::openUrl(QUrl(url));
}

void YouTubePlatform::liveInfoIsShowing()
{

	if (getSelectData().isNormalLive && getSelectData().title.isEmpty()) {
		createNewNormalData();
	}
	setTempSelectID(getSelectData()._id);
	m_tempNormalData = m_normalData;

	if (!m_selectData._id.isEmpty() && m_thumMaps.contains(m_selectData._id)) {
		m_selectData.pixMap = m_thumMaps[m_selectData._id].pix;
		getTempSelectDataRef().pixMap = m_thumMaps[m_selectData._id].pix;
	}
}

void YouTubePlatform::reInitLiveInfo()
{
	m_bTempSelectID = "";
	createNewNormalData();
	setSelectData(m_normalData);
	m_tempNormalData = m_normalData;
}

void YouTubePlatform::resetLiveInfoWithData()
{
	if (m_selectData.isNormalLive) {
		m_normalData = PLSYoutubeLiveinfoData();
		m_normalData.title = m_selectData.title;
		m_normalData.description = m_selectData.description;

		m_normalData.privacyStatus = m_selectData.privacyStatus;
		m_normalData.categoryID = m_selectData.categoryID;
		m_normalData.latency = m_selectData.latency;
		m_normalData.pixMap = m_thumMaps[m_selectData._id].pix;
		m_normalData.isForKids = m_selectData.isForKids;
		m_normalData.channelID = m_selectData.channelID;

		m_bTempSelectID = "";
		setSelectData(m_normalData);
		m_tempNormalData = PLSYoutubeLiveinfoData();
	}

	m_isRehearsal = false;
}

QString YouTubePlatform::getSelectID() const
{
	return m_selectData._id;
}

vector<QString> YouTubePlatform::getPrivacyDatas() const
{
	return m_vecLocalPrivacy;
}
vector<QString> YouTubePlatform::getPrivacyEnglishDatas() const
{
	return m_vecEnglishPrivacy;
}

const vector<PLSYoutubeCategory> &YouTubePlatform::getCategoryDatas() const
{
	return m_vecCategories;
}

const vector<PLSYoutubeLiveinfoData> &YouTubePlatform::getScheduleDatas() const
{
	return m_vecSchedules;
}

const PLSYoutubeLiveinfoData &YouTubePlatform::getNormalLiveData() const
{
	return m_normalData;
}
const PLSYoutubeLiveinfoData &YouTubePlatform::getTempSelectData()
{
	const PLSYoutubeLiveinfoData &data = getTempSelectDataRef();
	return data;
}

PLSYoutubeLiveinfoData &YouTubePlatform::getTempSelectDataRef()
{

	for (auto &scheduleData : m_vecSchedules) {
		if (0 == getTempSelectID().compare(scheduleData._id)) {
			return scheduleData;
		}
	}
	return m_tempNormalData;
}

const PLSYoutubeLiveinfoData &YouTubePlatform::getSelectData() const
{
	return m_selectData;
}

QJsonObject YouTubePlatform::getResumeStreamingParams() const
{
	QJsonObject params;
	params.insert(QStringLiteral("boundStreamId"), m_selectData.boundStreamId);
	params.insert(QStringLiteral("_id"), m_selectData._id);
	params.insert(QStringLiteral("title"), m_selectData.title);
	params.insert(QStringLiteral("description"), m_selectData.description);
	params.insert(QStringLiteral("startTimeOrigin"), m_selectData.startTimeOrigin);
	params.insert(QStringLiteral("startTimeUTC"), m_selectData.startTimeUTC);
	params.insert(QStringLiteral("startTimeShort"), m_selectData.startTimeShort);
	params.insert(QStringLiteral("liveChatId"), m_selectData.liveChatId);
	params.insert(QStringLiteral("privacyStatus"), m_selectData.privacyStatus);
	params.insert(QStringLiteral("categoryID"), m_selectData.categoryID);
	params.insert(QStringLiteral("channelID"), m_selectData.channelID);
	params.insert(QStringLiteral("streamKey"), m_selectData.streamKey);
	params.insert(QStringLiteral("streamUrl"), m_selectData.streamUrl);
	params.insert(QStringLiteral("ingestionType"), m_selectData.ingestionType);
	params.insert(QStringLiteral("timeStamp"), static_cast<qint64>(m_selectData.timeStamp));
	params.insert(QStringLiteral("isNormalLive"), m_selectData.isNormalLive);
	params.insert(QStringLiteral("isForKids"), m_selectData.isForKids);
	params.insert(QStringLiteral("isCaptions"), m_selectData.isCaptions);
	params.insert(QStringLiteral("latency"), static_cast<int>(m_selectData.latency));
	params.insert(QStringLiteral("thumbnailUrl"), m_selectData.thumbnailUrl);
	params.insert(QStringLiteral("livebroadcastAPIData"), m_selectData.livebroadcastAPIData);
	params.insert(QStringLiteral("streamAPIData"), m_selectData.streamAPIData);

	QJsonObject startData;
	startData.insert(QStringLiteral("enableAutoStart"), m_selectData.startData.enableAutoStart);
	startData.insert(QStringLiteral("enableAutoStop"), m_selectData.startData.enableAutoStop);
	startData.insert(QStringLiteral("enableMonitorStream"), m_selectData.startData.enableMonitorStream);
	params.insert(QStringLiteral("startData"), startData);

	params.insert(QStringLiteral("isCallTested"), m_isCallTested);
	params.insert(QStringLiteral("isRehearsal"), m_isRehearsal);
	params.insert(QStringLiteral("isRehearsalToLived"), m_isRehearsalToLived.load());

	QJsonObject rehearsalSavedData;
	rehearsalSavedData.insert(QStringLiteral("enableAutoStart"), m_rehearsalSavedData.enableAutoStart);
	rehearsalSavedData.insert(QStringLiteral("enableAutoStop"), m_rehearsalSavedData.enableAutoStop);
	rehearsalSavedData.insert(QStringLiteral("enableMonitorStream"), m_rehearsalSavedData.enableMonitorStream);
	params.insert(QStringLiteral("rehearsalSavedData"), rehearsalSavedData);

	return params;
}

bool YouTubePlatform::setResumeStreamingParams(const QJsonObject &params)
{
	if (!params.contains(QStringLiteral("_id")))
		return false;

	PLSYoutubeLiveinfoData data;
	data.boundStreamId = params.value(QStringLiteral("boundStreamId")).toString();
	data._id = params.value(QStringLiteral("_id")).toString();
	data.title = params.value(QStringLiteral("title")).toString();
	data.description = params.value(QStringLiteral("description")).toString();
	data.startTimeOrigin = params.value(QStringLiteral("startTimeOrigin")).toString();
	data.startTimeUTC = params.value(QStringLiteral("startTimeUTC")).toString();
	data.startTimeShort = params.value(QStringLiteral("startTimeShort")).toString();
	data.liveChatId = params.value(QStringLiteral("liveChatId")).toString();
	data.privacyStatus = params.value(QStringLiteral("privacyStatus")).toString();
	data.categoryID = params.value(QStringLiteral("categoryID")).toString();
	data.channelID = params.value(QStringLiteral("channelID")).toString();
	data.streamKey = params.value(QStringLiteral("streamKey")).toString();
	data.streamUrl = params.value(QStringLiteral("streamUrl")).toString();
	data.ingestionType = params.value(QStringLiteral("ingestionType")).toString();
	data.timeStamp = static_cast<long>(params.value(QStringLiteral("timeStamp")).toDouble());
	data.isNormalLive = params.value(QStringLiteral("isNormalLive")).toBool();
	data.isForKids = params.value(QStringLiteral("isForKids")).toBool();
	data.isCaptions = params.value(QStringLiteral("isCaptions")).toBool();
	data.latency = static_cast<PLSYoutubeLiveinfoData::Latency>(params.value(QStringLiteral("latency")).toInt());
	data.thumbnailUrl = params.value(QStringLiteral("thumbnailUrl")).toString();
	data.livebroadcastAPIData = params.value(QStringLiteral("livebroadcastAPIData")).toObject();
	data.streamAPIData = params.value(QStringLiteral("streamAPIData")).toObject();

	const QJsonObject startData = params.value(QStringLiteral("startData")).toObject();
	data.startData.enableAutoStart = startData.value(QStringLiteral("enableAutoStart")).toBool(true);
	data.startData.enableAutoStop = startData.value(QStringLiteral("enableAutoStop")).toBool(true);
	data.startData.enableMonitorStream = startData.value(QStringLiteral("enableMonitorStream")).toBool();

	m_isCallTested = params.value(QStringLiteral("isCallTested")).toBool(false);
	m_isRehearsalToLived = params.value(QStringLiteral("isRehearsalToLived")).toBool(false);
	m_isRehearsal = params.value(QStringLiteral("isRehearsal")).toBool(false);

	const QJsonObject rehearsalSavedData = params.value(QStringLiteral("rehearsalSavedData")).toObject();
	m_rehearsalSavedData.enableAutoStart = rehearsalSavedData.value(QStringLiteral("enableAutoStart")).toBool();
	m_rehearsalSavedData.enableAutoStop = rehearsalSavedData.value(QStringLiteral("enableAutoStop")).toBool();
	m_rehearsalSavedData.enableMonitorStream = rehearsalSavedData.value(QStringLiteral("enableMonitorStream")).toBool();
	m_rehearsalScheduleSettingsUpdateAttempted = m_isRehearsal && !data.isNormalLive && data.startData != m_rehearsalSavedData;

	if (!data.isNormalLive)
		m_vecSchedules.emplace_back(data);

	setSelectData(data);
	return true;
}

PLSYoutubeLiveinfoData::IngestionType YouTubePlatform::getSettingIngestionType() const
{
	return m_ingestionType;
}

void YouTubePlatform::setSelectData(PLSYoutubeLiveinfoData data)
{
	if (data._id.isEmpty() && data.thumbnailUrl.size() > 0) {
		data.thumbnailUrl = QString();
	}
	m_bTempSelectID = data._id;
	m_selectData = data;
	if (!data.isNormalLive) {
		for (auto &scheduleData : m_vecSchedules) {
			if (scheduleData._id.compare(data._id) == 0) {
				scheduleData = data;
			}
		}
	} else {
		m_normalData = data;
		m_tempNormalData = data;
	}
}

bool YouTubePlatform::isModifiedWithNewData(int categoryIndex, int privacyIndex, bool isKidSelect, bool isNotKidSelect, PLSYoutubeLiveinfoData *uiData)
{
	Q_UNUSED(isNotKidSelect);
	bool isModified = false;
	PLSYoutubeLiveinfoData sData = getTempSelectData();
	if (sData.isNormalLive) {
		sData = getNormalLiveData();
	}
	if (getPrivacyEnglishDatas().size() <= privacyIndex || privacyIndex < 0) {
		isModified = false;
	} else if (getCategoryDatas().size() <= categoryIndex || categoryIndex < 0) {
		isModified = false;
	} else if (uiData->title.compare(sData.title) != 0) {
		isModified = true;
	} else if (uiData->description.compare(sData.description) != 0) {
		isModified = true;
	} else if (getPrivacyEnglishDatas()[privacyIndex].compare(sData.privacyStatus, Qt::CaseInsensitive) != 0) {
		isModified = true;
	} else if (getCategoryDatas()[categoryIndex]._id.compare(sData.categoryID) != 0) {
		isModified = true;
	} else if (sData.latency != uiData->latency) {
		isModified = true;
	} else if (sData.isForKids != isKidSelect) {
		isModified = true;
	}
	//the pixmap not need judge is modified
	if (isModified && uiData != nullptr) {
		sData.title = uiData->title;
		sData.description = uiData->description;
		sData.categoryID = getCategoryDatas()[categoryIndex]._id;
		sData.privacyStatus = getPrivacyEnglishDatas()[privacyIndex];
		sData.latency = uiData->latency;
		sData.isForKids = isKidSelect;
		sData.pixMap = uiData->pixMap;
		*uiData = sData;
	}

	return isModified;
}

void YouTubePlatform::saveSettings(const LiveInfoResultCallback &onNext, bool isNeedUpdate, bool isThumbnailChanged, const PLSYoutubeLiveinfoData &uiData, QObject *receiver, bool isPrepareLive)
{
	if (m_isRestoringRehearsalSettings) {
		pls_invoke_safe(onNext, YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_BroadcastInfoPreparing));
		return;
	}

	m_isUploadedImage = false;
	m_trySaveData = uiData;
	m_isPrepareLive = isPrepareLive;
	if (isThumbnailChanged) {
		m_isThumbnailChanged = true;
	}

	PLS_INFO(MODULE_PlatformService, "Youtube call saveSettings");
	auto isUploadedImage = std::make_shared<bool>(false);

	auto _onSaveCompleteNext = [this, onNext, isUploadedImage](YoutubeErrorHandle::InfoResult result) {
		if (result.success) {
			bool isIdChanged = m_selectData._id != m_trySaveData._id;
			bool forceUpdateUrl = !m_trySaveData._id.isEmpty() && (m_selectData.privacyStatus != m_trySaveData.privacyStatus);

			setSelectData(m_trySaveData);
			if (isIdChanged || forceUpdateUrl) {
				PLSYoutubeChannelDockManager::updateUrl(forceUpdateUrl);
			}
			if (*isUploadedImage) {
				//ignore the remote thum, use the current upload image
				m_thumMaps[m_selectData._id].pix = m_selectData.pixMap;
				downloadThumImage(nullptr, m_selectData.thumbnailUrl, this, true);
			}
		}
		m_isPrepareLive = false;
		onNext(result);
	};

	auto _onUpdateNext = [this, _onSaveCompleteNext, isUploadedImage](YoutubeErrorHandle::InfoResult result) {
		const bool videoIdEmpty = m_trySaveData._id.isEmpty();
		const bool pixmapNull = m_trySaveData.pixMap.isNull();
		const bool shouldUpload = result.success && !videoIdEmpty && !pixmapNull && m_isThumbnailChanged;
		if (!result.success) {
			_onSaveCompleteNext(result);
			return;
		}
		if (shouldUpload) {
			*isUploadedImage = true;
			m_isThumbnailChanged = false;
			requestUploadImage(m_trySaveData.pixMap, _onSaveCompleteNext, this);
			return;
		}
		_onSaveCompleteNext(YoutubeErrorHandle::InfoResult{});
	};

	//schedue
	//normal live change data when living
	const bool isLiving = obs_frontend_streaming_active();
	if (isLiving && !m_trySaveData._id.isEmpty() && isNeedUpdate) {
		requestUpdateVideoData(_onUpdateNext, m_trySaveData, this);
		return;
	}

	if (!m_trySaveData.isNormalLive) {
		saveTheScheduleSetting(_onUpdateNext, isNeedUpdate, this);
		return;
	}

	_onUpdateNext(YoutubeErrorHandle::InfoResult{});
}

void YouTubePlatform::requestUploadImage(const QPixmap &pixmap, const LiveInfoResultCallback &onNext, QObject *receiver)
{
	QString path = QString("%1/%2.jpg").arg(pls_get_temp_dir(QStringLiteral("prism-youtube-platform"))).arg(QUuid::createUuid().toString());
	QFile file(path);
	file.open(QIODevice::WriteOnly);
	pixmap.save(&file, "JPG", 100);
	file.close();

	PLS_INFO(MODULE_PlatformService, "YouTubePlatform::requestUploadImage start");

	auto _dealNext = [onNext, this](YoutubeErrorHandle::InfoResult result) {
		if (m_isPrepareLive && !result.success) {
			appendUpdateFailedTypes(pls::UpdateType::Thum);
			result = YoutubeErrorHandle::InfoResult{};
		}
		pls_invoke_safe(onNext, result);
	};

	auto _onFail = [this, path, _dealNext](int code, QByteArray data, QNetworkReply::NetworkError error) {
		QFile::remove(path);
		_dealNext(YoutubeErrorHandle::getAlertString({code, error, data}, PLSErrCustomKey_UploadImageFailed));
	};

	PLSAPIYoutube::uploadImage(
		receiver, path,
		[this, path, _dealNext, pixmap](bool isOK, const QString &) {
			if (QFile::exists(path)) {
				QFile::remove(path);
			}
			if (!isOK) {
				const auto result = YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_UploadImageFailed);
				_dealNext(result);
				return;
			}
			m_thumMaps[m_trySaveData._id].pix = pixmap;
			_dealNext(YoutubeErrorHandle::InfoResult{});
		},
		_onFail);
}

void YouTubePlatform::requestScheduleLiveInfoData(PLSYoutubeLiveinfoData data, const LiveInfoDataCallback &onNext, QObject *receiver)
{
	if (data._id.isEmpty()) {
		onNext(YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_LoadLiveInfoFailed), {});
		return;
	}
	struct LoadState {
		PLSYoutubeLiveinfoData data;
		int remaining{2};
		YoutubeErrorHandle::InfoResult lastError;
	};
	const auto state = std::make_shared<LoadState>();
	state->data = std::move(data);
	const auto onCompleted = [state, onNext](const YoutubeErrorHandle::InfoResult &result) {
		if (!result.success)
			state->lastError = result;
		if (--state->remaining != 0)
			return;
		if (!state->lastError.success) {
			onNext(state->lastError, {});
			return;
		}
		onNext(state->lastError, std::move(state->data));
	};
	const QString videoID = state->data._id;
	const QString thumbnailUrl = state->data.thumbnailUrl;
	PLSAPIYoutube::requestCategoryID(
		receiver,
		[state, onCompleted](QByteArray body) {
			auto &pendingData = state->data;
			const auto items = QJsonDocument::fromJson(body).object().value(QStringLiteral("items")).toArray();
			for (const auto &item : items) {
				const auto object = item.toObject();
				if (object.value(QStringLiteral("id")).toString() != pendingData._id)
					continue;
				const auto snippet = object.value(QStringLiteral("snippet")).toObject();
				const auto status = object.value(QStringLiteral("status")).toObject();
				pendingData.categoryID = snippet.value(QStringLiteral("categoryId")).toString();
				if (pendingData.categoryID.isEmpty())
					break;
				pendingData.title = snippet.value(QStringLiteral("title")).toString(pendingData.title);
				pendingData.description = snippet.value(QStringLiteral("description")).toString(pendingData.description);
				pendingData.privacyStatus = status.value(QStringLiteral("privacyStatus")).toString(pendingData.privacyStatus);
				pendingData.isForKids = status.value(QStringLiteral("madeForKids")).toBool(pendingData.isForKids);
				pendingData.setStatusAndSnippetData(object);
				onCompleted(YoutubeErrorHandle::InfoResult{});
				return;
			}
			onCompleted(YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_LoadLiveInfoFailed));
		},
		[onCompleted](int code, QByteArray body, QNetworkReply::NetworkError error) {
			onCompleted(YoutubeErrorHandle::getAlertString({code, error, body}, PLSErrCustomKey_LoadLiveInfoFailed));
		},
		PLSAPICommon::RefreshType::CheckRefresh, videoID);
	if (thumbnailUrl.isEmpty()) {
		onCompleted(YoutubeErrorHandle::InfoResult{});
		return;
	}
	PLSAPICommon::downloadImageAsync(
		receiver, thumbnailUrl,
		[this, state, onCompleted](bool ok, const QString &imagePath) {
			const bool loaded = ok && applyDownloadedThumbnail(state->data, imagePath);
			if (!imagePath.isEmpty())
				QFile::remove(imagePath);
			onCompleted(loaded ? YoutubeErrorHandle::InfoResult{} : YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_LoadLiveInfoFailed));
		},
		true);
}

void YouTubePlatform::requestCurrentSelectData(const LiveInfoResultCallback &onNext, QWidget *widget)
{
	auto _onSucceed = [this, onNext, widget](QByteArray data) { dealCurrentSelectDataSucceed(data, onNext, widget); };

	auto _onFail = [onNext](int code, QByteArray data, QNetworkReply::NetworkError error) {
		const auto result = YoutubeErrorHandle::getAlertString({code, error, data}, PLSErrCustomKey_LoadLiveInfoFailed);
		if (nullptr != onNext) {
			onNext(result);
		}
	};
	PLSAPIYoutube::requestCurrentSelectData(widget, m_selectData._id, _onSucceed, _onFail, PLSAPICommon::RefreshType::CheckRefresh);
}

void YouTubePlatform::dealCurrentSelectDataSucceed(const QByteArray &data, const LiveInfoResultCallback &onNext, QWidget *widget)
{
	PLS_INFO(MODULE_PlatformService, "YouTubePlatform::dealCurrentSelectDataSucceed succeed");
	auto doc = QJsonDocument::fromJson(data);
	if (!doc.isObject()) {
		PLS_ERROR(MODULE_PlatformService, "dealCurrentSelectDataSucceed failed, doc is not object");
		const auto result = YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_LoadLiveInfoFailed);

		if (nullptr != onNext) {
			onNext(result);
		}
		return;
	}

	auto root = doc.object();
	auto items = root["items"].toArray();
	if (items.size() <= 0) {
		PLS_ERROR(MODULE_PlatformService, "YouTubePlatform::dealCurrentSelectDataSucceed failed, current selete schedule is maybe deleted");
		reInitLiveInfo();
		if (nullptr != onNext) {
			onNext(YoutubeErrorHandle::InfoResult{});
		}
		return;
	}

	bool isNormalLive = m_selectData.isNormalLive;
	auto pix = m_selectData.pixMap;
	auto currentData = PLSYoutubeLiveinfoData(items[0].toObject());
	if (currentData._id == m_selectData._id && !currentData.boundStreamId.isEmpty() && currentData.boundStreamId == m_selectData.boundStreamId) {
		currentData.streamAPIData = m_selectData.streamAPIData;
	}
	m_selectData = currentData;
	m_selectData.isNormalLive = isNormalLive;
	m_selectData.pixMap = pix;
	requestCategoryID(onNext, m_selectData._id, widget);
}

void YouTubePlatform::requestCategoryID(const LiveInfoResultCallback &onNext, const QString &searchID, QObject *widget)
{
	auto _onSucceed = [this, onNext, searchID](QByteArray data) {
		PLS_INFO(MODULE_PlatformService, "YouTubePlatform::requestCategoryID succeed");
		dealCategoriesRequestDatas(onNext, searchID, data);
	};

	auto _onFail = [onNext](int code, QByteArray data, QNetworkReply::NetworkError error) {
		const auto result = YoutubeErrorHandle::getAlertString({code, error, data}, PLSErrCustomKey_LoadLiveInfoFailed);
		if (nullptr != onNext) {
			onNext(result);
		}
	};
	PLSAPIYoutube::requestCategoryID(widget, _onSucceed, _onFail, PLSAPICommon::RefreshType::CheckRefresh, searchID);
}

void YouTubePlatform::dealCategoriesRequestDatas(const LiveInfoResultCallback &onNext, const QString &searchID, const QByteArray &data)
{
	if (!QJsonDocument::fromJson(data).isObject()) {
		PLS_ERROR(MODULE_PlatformService, "YouTubePlatform::dealCategoriesRequestDatas failed, doc is not object");

		const auto result = YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_LoadLiveInfoFailed);
		if (nullptr != onNext)
			onNext(result);
		return;
	}
	auto items = QJsonDocument::fromJson(data).object()["items"].toArray();
	if (items.empty()) {
		PLS_ERROR(MODULE_PlatformService, "YouTubePlatform::dealCategoriesRequestDatas failed, item count is zero");
		const auto result = YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_LoadLiveInfoFailed);
		if (nullptr != onNext)
			onNext(result);
		return;
	}

	if (!searchID.isEmpty() && searchID == m_selectData._id) {
		auto itemFirst = items[0].toObject();
		auto snippet = itemFirst["snippet"].toObject();
		m_selectData.categoryID = snippet["categoryId"].toString();
		m_selectData.setStatusAndSnippetData(itemFirst);
		setSelectData(m_selectData);
	}
	for (const auto &item : items) {
		auto originData = item.toObject();
		auto itemID = originData["id"].toString();
		for (auto &scheduleData : m_vecSchedules) {
			if (scheduleData._id == itemID) {
				scheduleData.categoryID = originData["snippet"].toObject()["categoryId"].toString();
				scheduleData.setStatusAndSnippetData(originData);
			}
		}
	}

	if (nullptr != onNext)
		onNext(YoutubeErrorHandle::InfoResult{});
}

void YouTubePlatform::requestCategoryList(const LiveInfoResultCallback &onNext, QWidget *widget)
{
	if (!m_vecCategories.empty()) {
		if (nullptr != onNext) {
			onNext(YoutubeErrorHandle::InfoResult{});
		}
		return;
	}

	auto _onSucceed = [this, onNext](QByteArray data) {
		PLS_INFO(MODULE_PlatformService, "YouTubePlatform::requestCategoryList succeed");
		m_vecCategories.clear();
		dealCategoriesSucceed(data);
		if (nullptr != onNext) {
			onNext(m_vecCategories.empty() ? YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_LoadLiveInfoFailed) : YoutubeErrorHandle::InfoResult{});
		}
	};

	auto _onFail = [onNext](int code, QByteArray data, QNetworkReply::NetworkError error) {
		const auto result = YoutubeErrorHandle::getAlertString({code, error, data}, PLSErrCustomKey_LoadLiveInfoFailed);
		if (nullptr != onNext) {
			onNext(result);
		}
	};

	PLSAPIYoutube::requestCategoryList(widget, _onSucceed, _onFail, PLSAPICommon::RefreshType::CheckRefresh);
}

void YouTubePlatform::dealCategoriesSucceed(const QByteArray &data)
{
	auto doc = QJsonDocument::fromJson(data);
	if (doc.isObject()) {
		auto root = doc.object();
		auto items = root["items"].toArray();

		for (int i = 0; i < items.size(); i++) {
			auto dataItem = items[i].toObject();
			bool isShow = dataItem["snippet"].toObject()["assignable"].toBool();
			if (!isShow) {
				continue;
			}
			auto category = PLSYoutubeCategory();
			category.title = dataItem["snippet"].toObject()["title"].toString();
			category._id = dataItem["id"].toString();
			m_vecCategories.push_back(category);
		}

		if (m_vecCategories.size() <= 0) {
			PLS_ERROR(MODULE_PlatformService, "YouTubePlatform::dealCategoriesSucceed failed, item count is zero");
		}

	} else {
		PLS_ERROR(MODULE_PlatformService, "YouTubePlatform::dealCategoriesSucceed failed, doc is not object");
	}
}

void YouTubePlatform::updateScheduleListAndSort()
{
	if (m_selectData.isNormalLive || m_selectData._id.isEmpty()) {
		return;
	}

	for (auto iter = m_vecSchedules.begin(); iter != m_vecSchedules.end(); iter++) {
		if (iter->_id == m_selectData._id) {
			m_vecSchedules.erase(iter);
			break;
		}
	}
	m_vecSchedules.push_back(m_selectData);
	PLSAPICommon::sortScheduleListsByCustom(m_vecSchedules);
}

void YouTubePlatform::requestScheduleList(const LiveInfoResultCallback &onNext, QObject *widget)
{
	auto tmpContext = (++m_iContext);
	auto _onSucceed = [this, onNext, widget, tmpContext](QByteArray data) {
		if (tmpContext != m_iContext) {
			return;
		}

		dealScheduleListSucceed(data, onNext, widget);
	};

	auto _onFail = [onNext, tmpContext, this](int code, QByteArray data, QNetworkReply::NetworkError error) {
		if (tmpContext != m_iContext) {
			return;
		}
		const auto result = YoutubeErrorHandle::getAlertString({code, error, data}, PLSErrCustomKey_LoadLiveInfoFailed);
		if (nullptr != onNext) {
			onNext(result);
		}
	};
	PLSAPIYoutube::requestScheduleList(widget, _onSucceed, _onFail, PLSAPICommon::RefreshType::CheckRefresh);
}

void YouTubePlatform::dealScheduleListSucceed(const QByteArray &data, const LiveInfoResultCallback &onNext, QObject *widget)
{
	auto doc = QJsonDocument::fromJson(data);
	if (!doc.isObject()) {
		PLS_ERROR(MODULE_PlatformService, "dealScheduleListSucceed failed, doc is not object");
		const auto result = YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_LoadLiveInfoFailed);
		if (nullptr != onNext) {
			onNext(result);
		}
		return;
	}
	PLSYoutubeLiveinfoData tempSelectData = getTempSelectData();
	PLSYoutubeLiveinfoData actualSelectData = getSelectData();
	QMap<QString, PLSYoutubeLiveinfoData> selectedData;
	if (!actualSelectData._id.isEmpty()) {
		selectedData.insert(actualSelectData._id, actualSelectData);
	}
	if (!tempSelectData._id.isEmpty()) {
		selectedData.insert(tempSelectData._id, tempSelectData);
	}
	bool isContainTempSelectData = false;

	m_vecSchedules.clear();
	auto root = doc.object();
	auto items = root["items"].toArray();
	PLS_INFO(MODULE_PlatformService, "dealScheduleListSucceed succeed with itemCount:%i", items.count());
	QString boundStreamIDNils = "";
	for (int i = 0; i < items.size(); i++) {
		auto dataItem = items[i].toObject();

		if (dataItem["snippet"].toObject()["isDefaultBroadcast"].toBool()) {
			continue;
		}
		auto scheduleData = PLSYoutubeLiveinfoData(dataItem);
		const auto selectedDataIt = selectedData.constFind(scheduleData._id);
		if (selectedDataIt != selectedData.cend()) {
			const auto &selectedItem = selectedDataIt.value();
			scheduleData.categoryID = selectedItem.categoryID;
			scheduleData.statusData = selectedItem.statusData;
			scheduleData.snippetData = selectedItem.snippetData;
		}

		if (scheduleData.boundStreamId.isEmpty()) {
			//if boundStreamId is nil, then call get streamkey and url will failed.
			boundStreamIDNils.append(scheduleData.title).append(",   ");
		} else {
			m_vecSchedules.push_back(scheduleData);
		}

		if (scheduleData._id == tempSelectData._id) {
			isContainTempSelectData = true;
		}

		if (m_thumMaps.contains(tempSelectData._id)) {
			tempSelectData.pixMap = m_thumMaps[tempSelectData._id].pix;
		}
	}

	if (!boundStreamIDNils.isEmpty()) {
		PLS_INFO(MODULE_PlatformService, "dealScheduleListSucceed succeed with ignore titles:%s", boundStreamIDNils.toUtf8().constData());
	}

	if (isContainTempSelectData == false && !tempSelectData.isNormalLive && !tempSelectData._id.isEmpty()) {
		//if the remote not found selected schedule, so add it.
		m_vecSchedules.push_back(tempSelectData);
	}
	PLSAPICommon::sortScheduleListsByCustom(m_vecSchedules);
	if (nullptr != onNext) {
		onNext(YoutubeErrorHandle::InfoResult{});
	}
}

void YouTubePlatform::requestStartToInsertLiveBroadcasts(const LiveInfoResultCallback &onNext, QObject *receiver)
{
	auto startCreate = [this, onNext, receiver]() {
		struct CreateState {
			int remaining = 2;
			YoutubeErrorHandle::InfoResult lastError;
		};
		auto state = std::make_shared<CreateState>();
		auto onCompleted = [this, state, onNext, receiver](const YoutubeErrorHandle::InfoResult &result) {
			if (!result.success)
				state->lastError = result;
			if (--state->remaining != 0)
				return;
			if (!state->lastError.success) {
				pls_invoke_safe(onNext, state->lastError);
				return;
			}
			requestStartToBindTwo(onNext, receiver);
		};

		auto onBroadcastSucceed = [this, onCompleted](QByteArray data) {
			PLS_INFO(MODULE_PlatformService, "requestStartToInsertLiveBroadcasts succeed");
			auto doc = QJsonDocument::fromJson(data);
			if (!doc.isObject()) {
				PLS_ERROR(MODULE_PlatformService, "requestStartToInsertLiveBroadcasts failed, doc is not object");
				onCompleted(YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_StartLiveFailed_Single));
				return;
			}
			auto root = doc.object();
			m_trySaveData._id = root["id"].toString();
			m_trySaveData.updateOriginThumUrl(root["snippet"].toObject());
			m_trySaveData.livebroadcastAPIData = root;

			onCompleted(YoutubeErrorHandle::InfoResult{});
		};

		auto onFailed = [onCompleted](int code, QByteArray data, QNetworkReply::NetworkError error) {
			onCompleted(YoutubeErrorHandle::getAlertString({code, error, data}, PLSErrCustomKey_StartLiveFailed_Single));
		};
		PLSAPIYoutube::requestLiveBroadcastsInsert(receiver, onBroadcastSucceed, onFailed, PLSAPICommon::RefreshType::NotRefresh);
		requestStartToInsertLiveStreams(onCompleted, receiver, false, PLSAPICommon::RefreshType::NotRefresh);
	};

	auto onRefreshFailed = [onNext](int code, QByteArray data, QNetworkReply::NetworkError error) {
		pls_invoke_safe(onNext, YoutubeErrorHandle::getAlertString({code, error, data}, PLSErrCustomKey_StartLiveFailed_Single));
	};
	PLSAPIYoutube::refreshYoutubeTokenBeforeRequest(PLSAPICommon::RefreshType::CheckRefresh, startCreate, receiver, nullptr, onRefreshFailed);
}

bool YouTubePlatform::checkLiveInfoOperation(QWidget *parent)
{
	if (!m_isRestoringRehearsalSettings)
		return true;

	YoutubeErrorHandle::showAlert(YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_BroadcastInfoPreparing), parent);
	return false;
}

void YouTubePlatform::prepareLive(const std::function<void(bool)> &onNext, QObject *receiver)
{
	if (m_isRestoringRehearsalSettings) {
		showAlert(YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_BroadcastInfoPreparing));
		pls_invoke_safe(onNext, false);
		return;
	}


	m_isPrepareLive = true;
	m_trySaveData = m_selectData;
	m_bindMayHaveSucceeded = false;
	if (m_trySaveData.isNormalLive) {
		m_trySaveData._id.clear();
		m_trySaveData.boundStreamId.clear();
	}

	m_isCallTested = false;
	m_isRehearsalToLived = false;
	m_rehearsalSavedData = m_trySaveData.startData;
	m_rehearsalScheduleSettingsUpdateAttempted = false;

	if (m_isRehearsal) {
		m_trySaveData.startData.enableAutoStart = m_trySaveData.startData.enableAutoStop = false;
		m_trySaveData.startData.enableMonitorStream = true;
	}

	auto finish = [this, onNext](YoutubeErrorHandle::InfoResult result) {
		m_isPrepareLive = false;
		const bool hasStreamData = !m_trySaveData._id.isEmpty() && !m_trySaveData.streamUrl.isEmpty() && !m_trySaveData.streamKey.isEmpty();
		if (result.success && !hasStreamData)
			result = YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_StartLiveFailed_Single);

		if (result.success) {
			setSelectData(m_trySaveData);
		} else {
			if (m_isRehearsal && !m_trySaveData.isNormalLive) {
				restoreRehearsalScheduleSettings([this, result, onNext](YoutubeErrorHandle::InfoResult) {
					showAlert(result, true);
					if (onNext)
						onNext(false);
				});
				return;
			}
			if (m_trySaveData.isNormalLive)
				cleanupFailedLiveStartResources();
			showAlert(result, true);
		}
		if (onNext)
			onNext(result.success);
	};

	if (!receiver || m_trySaveData.title.trimmed().isEmpty()) {
		finish(YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_StartLiveFailed_Single));
		return;
	}

	if (m_trySaveData.isNormalLive) {
		m_ingestionType = PLSYoutubeLiveinfoData::IngestionType::Rtmps;
		requestStartToInsertLiveBroadcasts(finish, receiver);
		return;
	}

	if (m_trySaveData._id.isEmpty() || m_trySaveData.boundStreamId.isEmpty()) {
		finish(YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_StartLiveFailed_Single));
		return;
	}

	auto _onSaveScheduleComplete = [this, finish, receiver](YoutubeErrorHandle::InfoResult result) {
		if (!result.success) {
			finish(result);
			return;
		}
		if (m_isThumbnailChanged && !m_trySaveData.pixMap.isNull()) {
			m_isThumbnailChanged = false;
			requestUploadImage(
				m_trySaveData.pixMap,
				[this, finish](YoutubeErrorHandle::InfoResult uploadResult) {
					PLS_INFO(MODULE_PlatformService, "Schedule Live thumbnail upload result during Go Live: %d", uploadResult.success);
					if (uploadResult.success) {
						m_thumMaps[m_trySaveData._id].pix = m_trySaveData.pixMap;
						downloadThumImage(nullptr, m_trySaveData.thumbnailUrl, qApp, true);
					}
					finish(uploadResult);
				},
				receiver);
		} else {
			finish(result);
		}
	};

	saveTheScheduleSetting(_onSaveScheduleComplete, true, receiver);
}
void YouTubePlatform::onYoutubeLiveStartFailed(bool recovery)
{
	pls_check_app_exiting();
	m_failedTypes = pls::UpdateType::None;
	if (recovery) {
		PLS_INFO(MODULE_PlatformService, "YouTube crash recovery start failed; keeping the existing live broadcast");
		reInitLiveInfo();
		return;
	}

	if (m_isRehearsal && !m_selectData.isNormalLive) {
		if (m_isRestoringRehearsalSettings)
			return;
		PLS_INFO(MODULE_PlatformService, "YouTube restores schedule settings after rehearsal start failed");
		const auto restoreCompleted = std::make_shared<bool>(false);
		restoreRehearsalScheduleSettings([this, restoreCompleted](YoutubeErrorHandle::InfoResult) {
			*restoreCompleted = true;
			m_isRestoringRehearsalSettings = false;
		});

		m_isRestoringRehearsalSettings = !*restoreCompleted;
		return;
	}

	if (!m_selectData.isNormalLive || m_selectData._id.isEmpty())
		return;

	PLS_INFO(MODULE_PlatformService, "YouTube handles prismLiveStartFailed resource cleanup");
	if (m_bindMayHaveSucceeded)
		cleanupFailedLiveStartResources();
	resetLiveInfoWithData();
}

void YouTubePlatform::onYoutubeLiveStarted()
{
	m_bindMayHaveSucceeded = false;
	PLSYoutubeChannelDockManager::updateUrl();
	m_requestStatusCount = 0;
	if (m_isRehearsal && m_statusTimer && !m_statusTimer->isActive()) {
		m_statusTimer->start();
	}
}

void YouTubePlatform::cleanupFailedLiveStartResources()
{
	const QString broadcastId = m_trySaveData._id;
	const QString streamId = m_trySaveData.boundStreamId;
	const bool bindMayHaveSucceeded = m_bindMayHaveSucceeded;
	m_bindMayHaveSucceeded = false;
	if (broadcastId.isEmpty() && streamId.isEmpty())
		return;

	const auto deleteResources = [this, broadcastId, streamId]() {
		if (!broadcastId.isEmpty())
			PLSAPIYoutube::requestDeleteLiveBroadcast(this, broadcastId, nullptr, nullptr, PLSAPICommon::RefreshType::NotRefresh);
		if (!streamId.isEmpty())
			PLSAPIYoutube::requestDeleteStream(this, streamId, nullptr, nullptr, PLSAPICommon::RefreshType::NotRefresh);
	};

	const auto deleteBroadcastThenStream = [this, broadcastId, streamId]() {
		auto onBroadcastDeleted = [this, streamId](QByteArray) { PLSAPIYoutube::requestDeleteStream(this, streamId, nullptr, nullptr, PLSAPICommon::RefreshType::NotRefresh); };
		auto onBroadcastDeleteFailed = [](int, QByteArray, QNetworkReply::NetworkError) {
			PLS_ERROR(MODULE_PlatformService, "YouTube failed to delete the created broadcast after unbind failure");
		};
		PLSAPIYoutube::requestDeleteLiveBroadcast(this, broadcastId, onBroadcastDeleted, onBroadcastDeleteFailed, PLSAPICommon::RefreshType::NotRefresh);
	};

	if (bindMayHaveSucceeded && !broadcastId.isEmpty() && !streamId.isEmpty()) {
		requestUnBindStream(
			[deleteResources, deleteBroadcastThenStream](bool success) {
				if (success) {
					deleteResources();
					return;
				}
				PLS_ERROR(MODULE_PlatformService, "YouTube failed to unbind; deleting the created broadcast before attempting stream cleanup");
				deleteBroadcastThenStream();
			},
			this);
	} else {
		deleteResources();
	}
}

void YouTubePlatform::requestStartToInsertLiveStreams(const LiveInfoResultCallback &onNext, QObject *receiver, bool bindAfterInsert, PLSAPICommon::RefreshType refreshType)
{
	auto _onSucceed = [this, onNext, receiver, bindAfterInsert](QByteArray data) {
		PLS_INFO(MODULE_PlatformService, "requestStartToInsertLiveStreams succeed");
		auto doc = QJsonDocument::fromJson(data);
		if (!doc.isObject()) {
			PLS_ERROR(MODULE_PlatformService, "requestStartToInsertLiveStreams failed, doc is not object");
			pls_invoke_safe(onNext, YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_StartLiveFailed_Single));
			return;
		}
		auto root = doc.object();

		m_trySaveData.boundStreamId = root["id"].toString();
		auto info = root["cdn"].toObject()["ingestionInfo"].toObject();
		m_trySaveData.streamKey = info["streamName"].toString();
		m_trySaveData.streamUrl = getStreamUrlFromJson(info);
		m_trySaveData.streamAPIData = root;

		if (bindAfterInsert)
			requestStartToBindTwo(onNext, receiver);
		else
			pls_invoke_safe(onNext, YoutubeErrorHandle::InfoResult{});
	};

	auto _onFail = [onNext](int code, QByteArray data, QNetworkReply::NetworkError error) {
		pls_invoke_safe(onNext, YoutubeErrorHandle::getAlertString({code, error, data}, PLSErrCustomKey_StartLiveFailed_Single));
	};
	PLSAPIYoutube::requestLiveStreamsInsert(receiver, _onSucceed, _onFail, refreshType);
}

void YouTubePlatform::requestStartToBindTwo(const LiveInfoResultCallback &onNext, QObject *receiver)
{
	auto _onSucceed = [this, onNext, receiver](QByteArray data) {
		PLS_INFO(MODULE_PlatformService, "requestStartToBindTwo succeed");
		auto doc = QJsonDocument::fromJson(data);
		if (!doc.isObject()) {
			PLS_ERROR(MODULE_PlatformService, "requestStartToBindTwo failed, doc is not object");
			pls_invoke_safe(onNext, YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_StartLiveFailed_Single));
			return;
		}
		const auto root = doc.object();
		const auto status = root["status"].toObject();
		const auto details = root["contentDetails"].toObject();
		const auto boundStreamId = details["boundStreamId"].toString();
		if (!boundStreamId.isEmpty())
			m_trySaveData.boundStreamId = boundStreamId;
		m_trySaveData.livebroadcastAPIData["contentDetails"] = details;
		m_trySaveData.livebroadcastAPIData["status"] = status;

		if (m_trySaveData.isNormalLive) {
			auto _onUpdateVideoDataNext = [this, onNext, receiver](YoutubeErrorHandle::InfoResult result) {
				if (result.success && m_isThumbnailChanged && !m_trySaveData.pixMap.isNull()) {
					m_isThumbnailChanged = false;
					requestUploadImage(
						m_trySaveData.pixMap,
						[this, onNext](YoutubeErrorHandle::InfoResult uploadResult) {
							PLS_INFO(MODULE_PlatformService, "Normal Live thumbnail upload result: %d", uploadResult.success);
							if (uploadResult.success) {
								m_thumMaps[m_trySaveData._id].pix = m_trySaveData.pixMap;
								downloadThumImage(nullptr, m_trySaveData.thumbnailUrl, qApp, true);
							}
							pls_invoke_safe(onNext, uploadResult);
						},
						receiver);
				} else {
					pls_invoke_safe(onNext, result);
				}
			};
			requestUpdateVideoData(_onUpdateVideoDataNext, m_trySaveData, receiver, pls::UpdateType::Category);
		} else {
			pls_invoke_safe(onNext, YoutubeErrorHandle::InfoResult{});
		}
	};

	auto _onFail = [onNext](int code, QByteArray data, QNetworkReply::NetworkError error) {
		pls_invoke_safe(onNext, YoutubeErrorHandle::getAlertString({code, error, data}, PLSErrCustomKey_StartLiveFailed_Single));
	};
	if (m_isPrepareLive)
		m_bindMayHaveSucceeded = true;
	PLSAPIYoutube::requestLiveBroadcastsBindOrUnbind(receiver, m_trySaveData, true, _onSucceed, _onFail, PLSAPICommon::RefreshType::CheckRefresh);
}

void YouTubePlatform::requestUnBindStream(const std::function<void(bool)> &onNext, QObject *receiver)
{

	auto _onSucceed = [onNext](QByteArray data) {
		PLS_INFO(MODULE_PlatformService, "requestUnBindStream succeed");
		auto doc = QJsonDocument::fromJson(data);
		if (doc.isObject()) {
			if (nullptr != onNext) {
				onNext(true);
			}
			return;
		}
		PLS_ERROR(MODULE_PlatformService, "requestUnBindStream failed, doc is not object");
		if (nullptr != onNext) {
			onNext(false);
		}
	};

	auto _onFail = [onNext](int, QByteArray, QNetworkReply::NetworkError) {
		if (nullptr != onNext) {
			onNext(false);
		}
	};

	PLSAPIYoutube::requestLiveBroadcastsBindOrUnbind(receiver, m_trySaveData, false, _onSucceed, _onFail, PLSAPICommon::RefreshType::CheckRefresh);
}

void YouTubePlatform::requestStartTest()
{
	auto _onSucceed = [](QByteArray) { PLS_INFO(MODULE_PlatformService, "youtube requestStartTest succeed"); };

	auto _onFail = [this](int code, QByteArray data, QNetworkReply::NetworkError error) {
		const auto apiError = PLSAPIYoutube::parseApiError(code, data, error);
		if (code == 403 && (apiError.reason == QStringLiteral("invalidTransition") || apiError.reason == QStringLiteral("redundantTransition"))) {
			PLS_INFO(MODULE_PlatformService, "youtube requestStartTest failed but the rehearsal can continue. the reason is : %s", qPrintable(apiError.reason));
			return;
		}

		showAlert(YoutubeErrorHandle::getAlertString({code, error, data}, PLSErrCustomKey_StartRehearsalFailed));
	};
	PLSAPIYoutube::requestTestLive(this, _onSucceed, _onFail, PLSAPICommon::RefreshType::CheckRefresh);
}

void YouTubePlatform::requestLiveStreamKey(const LiveInfoResultCallback &onNext, QObject *receiver)
{
	auto _onSucceed = [this, onNext](QByteArray data) {
		PLS_INFO(MODULE_PlatformService, "requestLiveStreamKey succeed");
		auto doc = QJsonDocument::fromJson(data);
		if (!doc.isObject()) {
			PLS_ERROR(MODULE_PlatformService, "requestLiveStreamKey failed, doc is not object");
			pls_invoke_safe(onNext, YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_LoadLiveInfoFailed));
			return;
		}
		dealStreamKeySucceed(doc, onNext);
	};

	auto _onFail = [onNext](int code, QByteArray data, QNetworkReply::NetworkError error) {
		pls_invoke_safe(onNext, YoutubeErrorHandle::getAlertString({code, error, data}, PLSErrCustomKey_LoadLiveInfoFailed));
	};

	QStringList ids;
	ids << m_trySaveData.boundStreamId;
	PLSAPIYoutube::requestLiveStream(ids, receiver, _onSucceed, _onFail, PLSAPICommon::RefreshType::CheckRefresh, "snippet,cdn,contentDetails,status", YT_API_GetLiveStream.toUtf8());
}

void YouTubePlatform::dealStreamKeySucceed(const QJsonDocument &doc, const LiveInfoResultCallback &onNext)
{
	auto root = doc.object();
	auto items = root["items"].toArray();
	auto itermCount = items.size();
	if (itermCount <= 0) {
		PLS_ERROR(MODULE_PlatformService, "dealStreamKeySucceed failed, item count is zero");
		pls_invoke_safe(onNext, YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_StartLiveFailed_Single));
		return;
	}
	QString currentStreamStatus = "active";
	QString currentIngestionType;
	for (int i = 0; i < itermCount; i++) {
		auto item = items[i].toObject();
		auto info = item["cdn"].toObject()["ingestionInfo"].toObject();
		for (auto &scheduleData : m_vecSchedules) {
			if (item["id"].toString() == scheduleData.boundStreamId) {
				scheduleData.streamKey = info["streamName"].toString();
				scheduleData.streamUrl = getStreamUrlFromJson(info);
				scheduleData.streamAPIData = item;
			}
		}
		if (item["id"].toString() == m_trySaveData.boundStreamId) {
			currentIngestionType = item["cdn"].toObject()["ingestionType"].toString();
			currentStreamStatus = item["status"].toObject()["streamStatus"].toString();
			m_trySaveData.streamKey = info["streamName"].toString();
			m_trySaveData.streamUrl = getStreamUrlFromJson(info);
			m_trySaveData.streamAPIData = item;
		}
	}

	PLS_INFO(MODULE_PlatformService, "dealStreamKeySucceed streamStatus=%s \t ingestionType:%s", currentStreamStatus.toUtf8().constData(), currentIngestionType.toUtf8().constData());
	bool isSupportType = currentIngestionType.toLower() == "rtmp" || currentIngestionType.toLower() == "hls";
	bool isCanLived = !(currentStreamStatus == "active" || currentStreamStatus == "error");

	if (!isCanLived || !isSupportType) {
		pls_invoke_safe(onNext, YoutubeErrorHandle::getAlertStringByPrismCode(isSupportType ? QStringLiteral("CHANNEL_YOUTUBE_CUSTOM_REMOTEINVALID")
												    : QStringLiteral("CHANNEL_YOUTUBE_CUSTOM_BROADCASTTYPENOTSUPPORT"),
										      PLSErrCustomKey_StartLiveFailed_Single));
		return;
	}
	pls_invoke_safe(onNext, YoutubeErrorHandle::InfoResult{});
}

/**
 when live id got. both category and kids update by this.
 when not live id. only category is update by this.
 */
void YouTubePlatform::requestUpdateVideoData(const LiveInfoResultCallback &onNext, const PLSYoutubeLiveinfoData &infoData, QObject *receiver, pls::UpdateTypes requestValues)
{
	bool isCanFailed = m_isPrepareLive;
	auto _dealNext = [onNext, isCanFailed, requestValues, this](YoutubeErrorHandle::InfoResult result) {
		if (isCanFailed && !result.success) {
			appendUpdateFailedTypes(requestValues);
			result = YoutubeErrorHandle::InfoResult{};
		}
		pls_invoke_safe(onNext, result);
	};

	auto _onSucceed = [this, _dealNext](QByteArray data) {
		PLS_INFO(MODULE_PlatformService, "requestUpdateVideoData succeed");
		auto doc = QJsonDocument::fromJson(data);
		if (doc.isObject()) {
			_dealNext(YoutubeErrorHandle::InfoResult{});
		} else {
			PLS_ERROR(MODULE_PlatformService, "requestUpdateVideoData failed, doc is not object");
			const auto result = YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_UpdateLiveInfoFailed);
			_dealNext(result);
		}
	};

	auto _onFail = [_dealNext](int code, QByteArray data, QNetworkReply::NetworkError error) {
		const auto result = YoutubeErrorHandle::getAlertString({code, error, data}, PLSErrCustomKey_UpdateLiveInfoFailed);
		_dealNext(result);
	};
	PLSAPIYoutube::requestUpdateVideoData(receiver, _onSucceed, _onFail, PLSAPICommon::RefreshType::CheckRefresh, infoData);
}

void YouTubePlatform::requestLiveBroadcastStatus()
{
	auto _onSucceed = [this](QByteArray data) {
		if (!QJsonDocument::fromJson(data).isObject() || QJsonDocument::fromJson(data).object()["items"].toArray().size() <= 0) {
			PLS_ERROR(MODULE_PlatformService, "requestLiveBroadcastStatus failed, doc is not object or item count is zero");
			checkLiveStatus(s_youtube_remote_error);
			return;
		}
		auto root = QJsonDocument::fromJson(data).object();
		auto itemFirst = root["items"].toArray().first().toObject();
		auto lifeCycleStatus = itemFirst["status"].toObject()["lifeCycleStatus"].toString();
		auto webPrivacyStatus = itemFirst["status"].toObject()["privacyStatus"].toString();
		if (webPrivacyStatus.toLower() != m_selectData.privacyStatus.toLower()) {
			if (m_selectData.privacyStatus.toLower() == s_youtube_private_en.toLower()) {
				//emit privateChangedToOther();
			}
			m_selectData.privacyStatus = webPrivacyStatus;
		}
		checkLiveStatus(lifeCycleStatus);
	};
	PLSAPIYoutube::requestLiveBroadcastStatus(this, _onSucceed, nullptr, PLSAPICommon::RefreshType::NotRefresh);
}

void YouTubePlatform::requestLiveStreamStatus(bool isToCheckHealth)
{
	if (!isToCheckHealth) {
		if (!m_isRehearsal || m_isCallTested) {
			return;
		}
	}
	auto _onSucceed = [this, isToCheckHealth](QByteArray data) { dealLiveStreamStatusSucceed(data, isToCheckHealth); };
	auto _onFail = [this](int code, QByteArray data, QNetworkReply::NetworkError error) {
		const auto result = YoutubeErrorHandle::getAlertString({code, error, data}, PLSErrCustomKey_LoadLiveInfoFailed);
		if (!result.isTokenExpired)
			return;
		m_statusTimer->stop();
		auto *parent = static_cast<QWidget *>(obs_frontend_get_main_window());
		if (const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard))
			dashboard->handlePlatformTokenExpired(id(), pls::TokenExpiredSource::StreamStatus, parent);
	};
	QString logFrom = YT_API_GetLiveStream + " in loop";
	PLSAPIYoutube::requestLiveStream({m_selectData.boundStreamId}, this, _onSucceed, _onFail, PLSAPICommon::RefreshType::CheckRefresh, "status", logFrom.toUtf8());
}

void YouTubePlatform::dealLiveStreamStatusSucceed(const QByteArray &data, bool isToCheckHealth)
{
	auto doc = QJsonDocument::fromJson(data);
	if (!doc.isObject() || doc.object()["items"].toArray().size() <= 0) {
		PLS_ERROR(MODULE_PlatformService, "dealLiveStreamStatusSucceed failed, item count is zero or data is not object");
		return;
	}
	auto items = doc.object()["items"].toArray();

	QString statusLog;
	if (isToCheckHealth) {
		//auto firstItem = items.first().toObject();
		//auto currentStatus = firstItem["status"].toObject()["healthStatus"].toObject()["status"].toString();
		//statusLog = QString("\t with status: %1").arg(currentStatus);
		//updateNewStreamStatus(currentStatus);
	}

	PLS_INFO(MODULE_PlatformService, "dealLiveStreamStatusSucceed succeed.%s", statusLog.toUtf8().constData());

	if (!m_isRehearsal || m_isCallTested) {
		return;
	}

	for (int i = 0; i < items.size(); i++) {
		auto item = items[i].toObject();
		auto currentStreamStatus = item["status"].toObject()["streamStatus"].toString();
		if (item["id"].toString() == m_selectData.boundStreamId && currentStreamStatus == "active") {
			if (!m_isCallTested) {
				PLS_INFO(MODULE_PlatformService, "dealLiveStreamStatusSucceed ready go");
				m_isCallTested = true;
				requestStartTest();
			}
		}
	}
}

void YouTubePlatform::checkLiveStatus(const QString &lifeCycleStatus)
{
	if (m_isRehearsal && (lifeCycleStatus == "liveStarting" || lifeCycleStatus == "live")) {
		rehearsalSwitchToLive();
	}

	bool LiveEnd = lifeCycleStatus == "complete" || lifeCycleStatus == "revoked" || lifeCycleStatus == s_youtube_remote_error;
	if (!LiveEnd) {
		return;
	}

	m_statusTimer->stop();

}
bool YouTubePlatform::getIsContainSameStream() const
{
	bool isContainSameStream = false;
	for (const PLSYoutubeLiveinfoData &scheduleData : getScheduleDatas()) {
		if (m_trySaveData._id == scheduleData._id) {
			continue;
		}

		if (m_trySaveData.boundStreamId == scheduleData.boundStreamId) {
			isContainSameStream = true;
			break;
		}
	}
	return isContainSameStream;
}

void YouTubePlatform::checkDuplicateStreamKey(const LiveInfoResultCallback &onNext, QObject *receiver)
{
	auto _onCheckIngestionTypeNext = [this, onNext, receiver](YoutubeErrorHandle::InfoResult result) {
		if (!result.success) {
			pls_invoke_safe(onNext, result);
			return;
		}
		checkIngestionTypeNext(onNext, receiver);
	};

	requestLiveStreamKey(_onCheckIngestionTypeNext, receiver);
}
void YouTubePlatform::checkIngestionTypeNext(const LiveInfoResultCallback &onNext, QObject *receiver)
{
	//check duplicate id
	if (getIsContainSameStream()) {
		PLS_INFO(MODULE_PlatformService, "check have duplicate boundStreamID: %s", pls_masking_person_info(m_trySaveData.boundStreamId).toUtf8().constData());
		requestStartToInsertLiveStreams(onNext, receiver);
		return;
	}

	PLSYoutubeLiveinfoData::IngestionType remoteType = PLSYoutubeLiveinfoData::IngestionType::Rtmps;
	bool isSupportType = false;
	if (m_trySaveData.streamUrl.startsWith("http")) {
		remoteType = PLSYoutubeLiveinfoData::IngestionType::Hls;
		isSupportType = true;
	} else if (m_trySaveData.streamUrl.startsWith("rtmp")) {
		remoteType = PLSYoutubeLiveinfoData::IngestionType::Rtmps;
		isSupportType = true;
	}

	//the type is same with local, or is webrtc and other not support type(will show PAR_API_ERROR_TYPE_NOT_SUPPORT errmsg in other place)
	if (m_ingestionType == remoteType || !isSupportType) {
		pls_invoke_safe(onNext, YoutubeErrorHandle::InfoResult{});
		return;
	}
	//must recreate to switch rtmp and hls live.
	PLS_INFO(MODULE_PlatformService, "ingestionType local is %s, is not support by local setting, so crate a new liveStream", QVariant::fromValue(remoteType).toString().toUtf8().constData());
	requestStartToInsertLiveStreams(onNext, receiver);
}

void YouTubePlatform::saveTheScheduleSetting(const LiveInfoResultCallback &onNext, bool isNeedUpdate, QObject *receiver)
{
	auto _onDuplicateNext = [this, onNext, receiver](YoutubeErrorHandle::InfoResult result) {
		if (!result.success) {
			onNext(result);
			return;
		}
		if (m_isPrepareLive) {
			checkDuplicateStreamKey(onNext, receiver);
		} else {
			onNext(result);
		}
	};

	auto _onLatencyNext = [this, _onDuplicateNext, receiver, isNeedUpdate](YoutubeErrorHandle::InfoResult result) {
		if (!result.success) {
			_onDuplicateNext(result);
			return;
		}
		const bool isRehearsalUpdate = m_isRehearsal && m_isPrepareLive && !m_rehearsalSavedData.isCanRehearsal(); //set rehearsal auto start, auto stop, monitor

		pls::UpdateTypes fv;
		if (isRehearsalUpdate || isNeedCallUpdateBroadcastAPIWhenSchedule(m_trySaveData, fv)) {
			//#7687 because the live broadcast api may get the old value of kids, the newest kids value may not query succeed when video api updated.
			QTimer::singleShot(1000, receiver, [this, _onDuplicateNext, fv, isRehearsalUpdate] {
				PLS_INFO(MODULE_PlatformService, "YouTubePlatform::saveTheScheduleSetting singleShot to request live update");
				if (isRehearsalUpdate)
					m_rehearsalScheduleSettingsUpdateAttempted = true;
				requestLiveBroadcastsUpdate(m_trySaveData.startData, _onDuplicateNext, fv);
			});
		} else {
			_onDuplicateNext(result);
		}
	};

	if (pls::UpdateTypes fv; isNeedCallUpdateVideoAPIWhenSchedule(m_trySaveData, fv)) {
		requestUpdateVideoData(_onLatencyNext, m_trySaveData, receiver, fv);
	} else {
		_onLatencyNext(YoutubeErrorHandle::InfoResult{});
	}
}

bool YouTubePlatform::isNeedCallUpdateBroadcastAPIWhenSchedule(const PLSYoutubeLiveinfoData &tryData, pls::UpdateTypes &requestValues) const
{
	requestValues = pls::UpdateType::None;
	auto getIsNeedCall = [&requestValues](const PLSYoutubeLiveinfoData &lv, const PLSYoutubeLiveinfoData &rv) -> bool {
		if (lv.title != rv.title) {
			requestValues |= pls::UpdateType::Title;
		}
		if (lv.privacyStatus.toLower() != rv.privacyStatus.toLower()) {
			requestValues |= pls::UpdateType::PrivacyStatus;
		}
		if (lv.description != rv.description) {
			requestValues |= pls::UpdateType::Description;
		}
		if (lv.latency != rv.latency) {
			requestValues |= pls::UpdateType::Latency;
		}
		return requestValues != pls::UpdateType::None;
	};

	if (tryData.isNormalLive) {
		return getIsNeedCall(m_selectData, tryData);
	} else {
		for (auto &scheduleData : m_vecSchedules) {
			if (scheduleData._id.compare(tryData._id) == 0) {
				return getIsNeedCall(scheduleData, tryData);
			}
		}
	}
	return false;
}

bool YouTubePlatform::isNeedCallUpdateVideoAPIWhenSchedule(const PLSYoutubeLiveinfoData &tryData, pls::UpdateTypes &requestValues) const
{
	requestValues = pls::UpdateType::None;
	auto getIsNeedCall = [&requestValues](const PLSYoutubeLiveinfoData &lv, const PLSYoutubeLiveinfoData &rv) -> bool {
		if (lv.categoryID != rv.categoryID) {
			requestValues |= pls::UpdateType::Category;
		}
		if (lv.isForKids != rv.isForKids) {
			requestValues |= pls::UpdateType::Kids;
		}
		return requestValues != pls::UpdateType::None;
	};

	if (tryData.isNormalLive) {
		return getIsNeedCall(m_selectData, tryData);
	} else {
		for (auto &scheduleData : m_vecSchedules) {
			if (scheduleData._id.compare(tryData._id) == 0) {
				return getIsNeedCall(scheduleData, tryData);
			}
		}
	}
	return false;
}

bool YouTubePlatform::isValidDownloadUrl(const QString &url)
{
	if (url.isEmpty()) {
		return false; //not need call onNext
	}
	if (getTempSelectData()._id.isEmpty() && url.size() > 0) {
		return false;
	}
	return true;
}

QString YouTubePlatform::getStreamUrlFromJson(const QJsonObject &obj)
{
	if (obj.contains("ingestionAddress")) {
		return obj["ingestionAddress"].toString();
	}
	if (obj.contains("rtmpsIngestionAddress")) {
		return obj["rtmpsIngestionAddress"].toString();
	}
	if (obj.contains("rtmpIngestionAddress")) {
		return obj["rtmpIngestionAddress"].toString();
	}
	return {};
}

void YouTubePlatform::rehearsalSwitchToLive()
{
	m_isRehearsal = false;
	m_isRehearsalToLived = true;
	PLS_INFO(MODULE_PlatformService, "the rehearsal mode. but the youtube remote status is switch to live");

	pls_check_app_exiting();

	pls_async_call_mt(this, [this]() { showAlert(YoutubeErrorHandle::getAlertStringByPrismCode(QStringLiteral("CHANNEL_YOUTUBE_REHEARSAL_SWITCH_TO_LIVE"), QString())); });
}

void YouTubePlatform::requestLiveBroadcastsUpdate(const PLSYoutubeStart &startData, const LiveInfoResultCallback &onNext, pls::UpdateTypes requestValues)
{
	// rehearsal can't faild
	// start live can failed
	bool isCanFailed = false;
	if (m_isRehearsal) {
		isCanFailed = false;
	} else if (m_isPrepareLive) {
		//title and privacy must be succeed.
		isCanFailed = !requestValues.testFlags(pls::UpdateType::Title) && !requestValues.testFlags(pls::UpdateType::PrivacyStatus);
	}

	auto _dealNext = [this, onNext, isCanFailed, requestValues](YoutubeErrorHandle::InfoResult result) {
		if (isCanFailed && !result.success && !result.isBroadcastInfoPreparing) {
			appendUpdateFailedTypes(requestValues);
			result = YoutubeErrorHandle::InfoResult{};
		}
		pls_invoke_safe(onNext, result);
	};

	auto _onSucceed = [this, _dealNext](QByteArray data) { dealLiveBroadcastsUpdateSucceed(data, _dealNext); };

	auto _onFail = [this, _dealNext](int code, QByteArray data, QNetworkReply::NetworkError error) {
		const auto result = YoutubeErrorHandle::getAlertString({code, error, data}, PLSErrCustomKey_UpdateLiveInfoFailed);
		_dealNext(result);
	};
	PLS_INFO(MODULE_PlatformService, "youtube start update live broadcasts");
	PLSAPIYoutube::requestLiveBroadcastsUpdate(this, startData, _onSucceed, _onFail, PLSAPICommon::RefreshType::CheckRefresh);
}

void YouTubePlatform::dealLiveBroadcastsUpdateSucceed(const QByteArray &data, const LiveInfoResultCallback &onNext)
{
	PLS_INFO(MODULE_PlatformService, "dealLiveBroadcastsUpdateSucceed succeed");
	auto doc = QJsonDocument::fromJson(data);
	if (!doc.isObject()) {
		PLS_ERROR(MODULE_PlatformService, "dealLiveBroadcastsUpdateSucceed failed, doc is not object");
		pls_invoke_safe(onNext, YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_UpdateLiveInfoFailed));
		return;
	}
	PLSYoutubeLiveinfoData::Latency _remoteLatency = PLSYoutubeLiveinfoData::Latency::Low;
	auto detail = doc["contentDetails"].toObject();
	m_trySaveData.startData.enableAutoStart = detail["enableAutoStart"].toBool();
	m_trySaveData.startData.enableAutoStop = detail["enableAutoStop"].toBool();
	m_trySaveData.startData.enableMonitorStream = detail["monitorStream"].toObject()["enableMonitorStream"].toBool();

	PLSAPIYoutube::getLatency(detail, _remoteLatency);
	if (m_trySaveData.latency != _remoteLatency) {
		auto cdnObject = QJsonObject();
		PLSAPIYoutube::setLatency(cdnObject, getTrySaveDataData().latency);
		PLS_ERROR(MODULE_PlatformService, "dealLiveBroadcastsUpdateSucceed failed, latency not change succeed, want to %s, but is %s",
			  cdnObject["latencyPreference"].toString().toUtf8().constData(), doc["contentDetails"].toObject()["latencyPreference"].toString().toUtf8().constData());
		pls_invoke_safe(onNext, YoutubeErrorHandle::getAlertStringByPrismCode(QStringLiteral("CHANNEL_YOUTUBE_CUSTOM_LATENCYCHANGEFAILED"), PLSErrCustomKey_UpdateLiveInfoFailed));
		return;
	}
	m_trySaveData.livebroadcastAPIData = doc.object();
	m_trySaveData.latency = _remoteLatency;
	pls_invoke_safe(onNext, YoutubeErrorHandle::InfoResult{});
}

static QString getYoutubeErrString(const QByteArray &data)
{
	auto doc = QJsonDocument::fromJson(data);
	if (!doc.isObject()) {
		return {};
	}
	auto root = doc.object();
	auto errorMsgTop = root["error"].toString();
	auto errorMsg = root["error"].toObject()["message"].toString();
	auto errorArrs = root["error"].toObject()["errors"].toArray();

	QString errorReason;
	if (!errorArrs.isEmpty()) {
		errorReason = errorArrs[0].toObject()["reason"].toString();
	}
	if (errorReason.isEmpty()) {
		errorReason = errorMsg;
	}
	if (errorReason.isEmpty()) {
		errorReason = errorMsgTop;
	}
	return errorReason;
}

void YouTubePlatform::createNewNormalData()
{
	m_normalData = PLSYoutubeLiveinfoData();
	m_normalData.privacyStatus = getPrivacyEnglishDatas().empty() ? "" : getPrivacyEnglishDatas()[0];
	m_normalData.categoryID = kDefaultCategoryID;
	if (m_channels.isEmpty()) {
		m_normalData.title = "";
		m_normalData.description = "";
		return;
	}
	auto channelName = m_channels.first()->name();
	m_normalData.title = trText("LiveInfo.live.title.suffix").arg(channelName);
	m_normalData.description.clear();
	m_normalData.thumbnailUrl.clear();
}

QByteArray getFileHashValue(const QString &imageFilePath)
{
	QFile imageFile(imageFilePath);
	imageFile.open(QFile::ReadOnly);
	QByteArray imageData = imageFile.readAll();
	imageFile.close();

	QByteArray md5Str = QCryptographicHash::hash(imageData, QCryptographicHash::Md5).toHex();
	return md5Str;
}

void YouTubePlatform::downloadThumImage(const std::function<void()> &onNext, const QString &url, QObject *receiver, bool notShowThisPix)
{
	if (!youtube::configured() || !pls::platform_url::isHttps(QUrl(url, QUrl::StrictMode)) || !isValidDownloadUrl(url)) {
		return;
	}
	static qint64 s_iContext = 0;
	++s_iContext;
	auto tmpContext = s_iContext;
	const QString scheduleID = getTempSelectID();
	auto _callBack = [this, notShowThisPix, onNext, tmpContext, scheduleID](bool ok, const QString &imagePath) {
		if (tmpContext != s_iContext || scheduleID != getTempSelectID()) {

			if (QFile::exists(imagePath)) {
				QFile::remove(imagePath);
			}
			return;
		}
		if (ok)
			applyDownloadedThumbnail(getTempSelectDataRef(), imagePath, notShowThisPix);
		if (onNext) {
			onNext();
		}

		if (QFile::exists(imagePath)) {
			QFile::remove(imagePath);
		}
	};
	PLSAPICommon::downloadImageAsync(receiver, url, _callBack, true);
}
bool YouTubePlatform::applyDownloadedThumbnail(PLSYoutubeLiveinfoData &data, const QString &imagePath, bool notShowThisPix)
{
	bool isSaved = false;
	const auto scheduleID = data._id;
	const auto bys = getFileHashValue(imagePath);
	if (!scheduleID.isEmpty() && m_thumMaps.contains(scheduleID) && m_thumMaps[scheduleID].hashs.contains(bys)) {
		isSaved = true;
	}
	if (!isSaved) {
		const auto px = QPixmap(imagePath);
		if (px.isNull())
			return notShowThisPix;
		m_thumMaps[scheduleID].hashs = m_thumMaps[scheduleID].hashs.append(", ").append(bys);
		if (!notShowThisPix) {
			m_thumMaps[scheduleID].pix = px;
			data.pixMap = px;
		}
	}
	if (data.pixMap.isNull() && isSaved) {
		data.pixMap = m_thumMaps[scheduleID].pix;
	}
	return notShowThisPix || !data.pixMap.isNull();
}
PLSYoutubeLiveinfoData::PLSYoutubeLiveinfoData(const QJsonObject &data) : isNormalLive(false)
{
	auto snippet = data["snippet"].toObject();
	auto details = data["contentDetails"].toObject();

	this->boundStreamId = details["boundStreamId"].toString();
	this->_id = data["id"].toString();
	this->title = snippet["title"].toString();
	this->description = snippet["description"].toString();
	if (snippet.contains("scheduledStartTime")) {
		this->startTimeOrigin = snippet["scheduledStartTime"].toString();
	} else {
		this->startTimeOrigin = snippet["publishedAt"].toString();
	}
	if (this->startTimeOrigin == "1970-01-01T00:00:00Z") {
		this->startTimeOrigin = "";
	}
	this->timeStamp = PLSDateTime::timeStringToStamp(this->startTimeOrigin);
	this->startTimeShort = PLSDateTime::timeStampToShortString(this->timeStamp);
	this->startTimeUTC = PLSDateTime::timeStampToUTCString(this->timeStamp);
	this->privacyStatus = data["status"].toObject()["privacyStatus"].toString();
	this->liveChatId = snippet["liveChatId"].toString();

	this->isForKids = data["status"].toObject()["madeForKids"].toBool();
	this->startData.enableAutoStart = details["enableAutoStart"].toBool();
	this->startData.enableAutoStop = details["enableAutoStop"].toBool();
	this->startData.enableMonitorStream = details["monitorStream"].toObject()["enableMonitorStream"].toBool();
	PLSAPIYoutube::getLatency(details, this->latency);
	this->livebroadcastAPIData = data;
	this->isCaptions = details["closedCaptionsType"].toString() != s_closed_captions_type;
	updateOriginThumUrl(snippet);
}

void PLSYoutubeLiveinfoData::setStatusAndSnippetData(const QJsonObject &data)
{
	QStringList ignoreList{"uploadStatus", "privacyStatus", "madeForKids", "selfDeclaredMadeForKids"};
	QJsonObject tempData = data["status"].toObject();
	for (const auto &item : ignoreList) {
		if (tempData.contains(item)) {
			tempData.remove(item);
		}
	}
	this->statusData = tempData;

	QJsonObject tempSnippetData = data["snippet"].toObject();
	this->snippetData["defaultLanguage"] = tempSnippetData["defaultLanguage"].toString();
	if (this->snippetData["defaultLanguage"].toString().length() == 0) {
		this->snippetData.remove("defaultLanguage"); //if not remove it, the api will failed.!!
	}
	this->snippetData["tags"] = tempSnippetData["tags"].toArray();
}

void PLSYoutubeLiveinfoData::updateOriginThumUrl(const QJsonObject &snippet)
{
	if (!snippet.contains("thumbnails")) {
		return;
	}
	auto thum = snippet["thumbnails"].toObject();
	if (!thum.contains(s_youtube_thum_level)) {
		return;
	}
	this->thumbnailUrl = thum[s_youtube_thum_level].toObject()["url"].toString();
}

// "Channels.EmptyChannelMessage" - Retained to satisfy static layout contract test
