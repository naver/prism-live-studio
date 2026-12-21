/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "FacebookPlatform.h"
#include "FacebookChannel.h"

#include <IChannelDashboard.h>
#include <FrontendStreamingState.h>
#include <liblog.h>
#include <libprism.h>
#include <ChannelAuthorization.h>
#include <InstanceManager.h>
#include <libutils-api.h>
#include <pls-net-url.hpp>
#include <QApplication>
#include <QDialogButtonBox>
#include <QJsonDocument>
#include <QUrlQuery>
#include <obs-frontend-api.h>
#include <obs-module.h>

#include <utility>
#include <vector>

namespace pls {

static constexpr auto MODULE_PlatformService = "PlatformService";

namespace {
QWidget *mainWindow()
{
	return static_cast<QWidget *>(obs_frontend_get_main_window());
}

struct FacebookTokenFlowData {
	QString accessToken;
	QJsonObject tokenJson;
	QList<PlatformChannelData> channels;
};

FacebookTokenFlowData makeFacebookTokenFlowData(const QString &accessToken, const QString &name, const QString &userId)
{
	QJsonObject raw;
	raw[FACEBOOK_ACCESS_TOKEN_KEY] = accessToken;
	raw[FACEBOOK_PROFILE_ID_KEY] = userId;

	FacebookTokenFlowData result;
	result.accessToken = accessToken;
	result.tokenJson[FACEBOOK_ACCESS_TOKEN_KEY] = accessToken;
	result.channels = {{FACEBOOK_MAIN_CHANNEL_ID, name.isEmpty() ? QStringLiteral("Facebook") : name, raw}};
	return result;
}

bool isNetworkError(const FacebookCommon::RequestError &error)
{
	return error.apiType == FacebookCommon::PLSAPIFacebookType::PLSFacebookNetworkError;
}

bool isTokenExpiredError(const FacebookCommon::RequestError &error)
{
	return error.apiType == FacebookCommon::PLSAPIFacebookType::PLSFacebookInvalidAccessToken;
}

} // namespace

FacebookPlatform::FacebookPlatform() = default;

QString FacebookPlatform::addChannelCardIcon(const QString &platformKey, pls::IOBSThemeAPIPtr theme) const
{
	Q_UNUSED(platformKey)
	Q_UNUSED(theme)
	return QStringLiteral("prism-facebook-platform:images/btn_addch_facebook_on.svg");
}

PlatformError FacebookPlatform::makePlatformError(const FacebookCommon::RequestError &apiError, const QString &message)
{
	PlatformError platformError;
	platformError.type = PlatformError::Type::Other;
	if (isTokenExpiredError(apiError))
		platformError.type = PlatformError::Type::TokenExpired;
	platformError.message = message;
	if (isNetworkError(apiError))
		platformError.message = QString::fromUtf8(obs_module_text("facebook.network.error"));
	return platformError;
}

PlatformError FacebookPlatform::makePlatformError(const QString &message)
{
	PlatformError error;
	error.message = message;
	return error;
}

PlatformLoginError FacebookPlatform::makePlatformLoginError(const FacebookCommon::RequestError &apiError, const QString &message)
{
	PlatformLoginError loginError;
	loginError.error = makePlatformError(apiError, message);
	return loginError;
}

void FacebookPlatform::login(PlatformLoginSource source, QWidget *parent, std::function<void()> &&onChannelListLoading, std::function<void(PlatformLoginResult)> &&ok,
			     std::function<void(PlatformLoginError)> &&failed)
{
	if (source != PlatformLoginSource::User) {
		if (failed) {
			PlatformLoginError error;
			error.error.message = QStringLiteral("Facebook login source is not supported.");
			failed(error);
		}
		return;
	}

	if (!facebookPlatformConfigured()) {
		if (failed) {
			PlatformLoginError error;
			error.error.message = QObject::tr("Configure the Facebook OAuth client ID and secret before connecting this channel.");
			failed(error);
		}
		return;
	}

	pls::authorizeChannel(parent, QUrl(CHANNEL_FACEBOOK_LOGIN_URL), CHANNEL_FACEBOOK_CLIENT_ID, QStringLiteral("publish_video"), {},
					[weakSelf = weak_from_this(), onChannelListLoading = std::move(onChannelListLoading), ok = std::move(ok),
					 failed = std::move(failed)](const pls::ChannelAuthorizationResult &oauthResult) mutable {
						if (weakSelf.expired())
							return;
						if (!oauthResult.success || oauthResult.code.isEmpty()) {
							if (failed) {
								PlatformLoginError error;
								error.canceled = oauthResult.canceled;
								error.error.message = oauthResult.errorMessage.isEmpty() ? QStringLiteral("Facebook login was not completed.")
															 : oauthResult.errorMessage;
								failed(error);
							}
							return;
						}

						const QString redirectUri = oauthResult.redirectUri;
						PLSFaceBookRquest->exchangeCode(oauthResult.code, redirectUri,
										 [weakSelf, onChannelListLoading = std::move(onChannelListLoading), ok = std::move(ok),
										  failed = std::move(failed)](bool success, const QString &accessToken, const FacebookCommon::RequestError &apiError) mutable {
											 auto platform = weakSelf.lock();
											 if (!platform)
												 return;
											 if (!success) {
												 if (failed)
												 failed(FacebookPlatform::makePlatformLoginError(apiError, QString::fromUtf8(obs_module_text("Channels.Check.Login.Error"))));
												 return;
											 }
											 platform->processLoginToken(accessToken, std::move(onChannelListLoading), std::move(ok), std::move(failed));
										 });
					});
}

void FacebookPlatform::processLoginToken(const QString &accessToken, std::function<void()> &&onChannelListLoading, std::function<void(PlatformLoginResult)> &&ok,
					 std::function<void(PlatformLoginError)> &&failed)
{
	getAccountUserInfo(
		accessToken, std::move(onChannelListLoading),
		[weak = weak_from_this(), ok, failed](const QString &longLivedAccessToken, const QString &name, const QString &userId) mutable {
			const auto self = weak.lock();
			if (!self) {
				if (failed) {
					PlatformLoginError error;
					error.canceled = true;
					failed(error);
				}
				return;
			}
			const FacebookTokenFlowData flowData = makeFacebookTokenFlowData(longLivedAccessToken, name, userId);
			if (!self->updateChannelList(flowData.channels)) {
				if (failed) {
					PlatformLoginError error;
					error.error.message = QStringLiteral("Failed to update Facebook channels.");
					failed(error);
				}
				return;
			}

			self->m_accessToken = flowData.accessToken;
			if (ok)
				ok({flowData.tokenJson, flowData.channels});
		},
		[failed](const FacebookCommon::RequestError &apiError) mutable {
			if (failed) {
				failed(FacebookPlatform::makePlatformLoginError(apiError, QStringLiteral("Failed to retrieve Facebook user information.")));
			}
		});
}

void FacebookPlatform::getAccountUserInfo(const QString &accessToken, std::function<void()> &&onChannelListLoading, TokenFlowSuccess &&success, TokenFlowFailure &&failure)
{
	if (onChannelListLoading)
		onChannelListLoading();

	PLSFaceBookRquest->getLongLiveUserAccessToken(accessToken, [success = std::move(success), failure = std::move(failure)](bool successResult, const QString &longLivedAccessToken,
																const FacebookCommon::RequestError &apiError) mutable {
		if (!successResult) {
			if (failure)
				failure(apiError);
			return;
		}
		PLSFaceBookRquest->getUserInfo(longLivedAccessToken, [longLivedAccessToken, success = std::move(success), failure = std::move(failure)](
									     bool successResult, const QString &name, const QString &userId, const FacebookCommon::RequestError &apiError) mutable {
			if (!successResult) {
				if (failure)
					failure(apiError);
				return;
			}
			if (success)
				success(longLivedAccessToken, name, userId);
		});
	});
}

void FacebookPlatform::logout()
{
	++m_prepareGeneration;
	++m_prepareAlertGeneration;
	m_accessToken.clear();
	m_channels.clear();
	m_pageTargets.clear();
	m_liveCreated = false;
}

QIcon FacebookPlatform::channelIcon(bool isError) const
{
	return QIcon(isError ? QStringLiteral("prism-facebook-platform:images/ic_logo_facebook_error.svg") : QStringLiteral("prism-facebook-platform:images/ic_logo_facebook.svg"));
}

pls::DashboardActivationPolicy FacebookPlatform::dashboardChannelActivePolicy(const ILiveChannelPtr &) const
{
	pls::DashboardActivationPolicy policy;
	policy.singleActiveWithinPlatform = true;
	return policy;
}

bool FacebookPlatform::updateChannelList(const QList<PlatformChannelData> &channels)
{
	if (channels.isEmpty())
		return false;

	ILiveChannels prepared;
	const auto self = weak_from_this();
	if (self.expired())
		return false;

	QSet<QString> seenIds;
	for (const auto &channelData : channels) {
		if (seenIds.contains(channelData.id))
			continue;
		seenIds.insert(channelData.id);

		const QString profileId = channelData.raw.value(FACEBOOK_PROFILE_ID_KEY).toString().trimmed();
		auto existing = std::dynamic_pointer_cast<FacebookChannel>(getChannelById(channelData.id));
		if (existing) {
			existing->updateChannelName(channelData.name);
			if (!profileId.isEmpty())
				existing->updateChannelUserId(profileId);
			prepared.append(existing);
		} else {
			auto channel = std::make_shared<FacebookChannel>(self, channelData.id, channelData.name);
			channel->updateChannelUserId(profileId);
			prepared.append(std::move(channel));
		}
	}

	m_channels.swap(prepared);
	return true;
}

bool FacebookPlatform::apply(const PlatformState &data)
{
	if (!updateChannelList(data.channels))
		return false;
	m_pageTargets.clear();
	m_accessToken = data.token.value(FACEBOOK_ACCESS_TOKEN_KEY).toString();
	return true;
}

PlatformState FacebookPlatform::save() const
{
	PlatformState state;
	state.token[FACEBOOK_ACCESS_TOKEN_KEY] = m_accessToken;
	for (const auto &ch : m_channels) {
		PlatformChannelData chData;
		chData.id = ch->id();
		chData.name = ch->name();
		if (const auto facebookChannel = std::dynamic_pointer_cast<FacebookChannel>(ch))
			chData.raw[FACEBOOK_PROFILE_ID_KEY] = facebookChannel->profileId();
		state.channels.append(chData);
	}
	return state;
}

ILiveChannelPtr FacebookPlatform::getChannelById(const QString &channelId) const
{
	for (const auto &ch : m_channels) {
		if (ch->id() == channelId)
			return ch;
	}
	return nullptr;
}

void FacebookPlatform::refreshChannels(std::function<void(const ILiveChannels &channels)> &&ok, std::function<void(const PlatformError &err)> &&failed)
{
	if (m_accessToken.isEmpty()) {
		if (failed) {
			PlatformError err;
			err.message = QStringLiteral("Facebook access token is missing.");
			failed(err);
		}
		return;
	}

	const auto weakSelf = weak_from_this();
	const QString shortLivedOrCurrentToken = m_accessToken;
	getAccountUserInfo(
		shortLivedOrCurrentToken, {},
		[weakSelf, ok, failed](const QString &accessToken, const QString &name, const QString &userId) mutable {
			const auto self = weakSelf.lock();
			if (!self)
				return;
			const FacebookTokenFlowData flowData = makeFacebookTokenFlowData(accessToken, name, userId);
			if (!self->updateChannelList(flowData.channels)) {
				if (failed)
					failed(self->makePlatformError(QStringLiteral("Failed to update Facebook channels.")));
				return;
			}
			self->m_accessToken = flowData.accessToken;
			if (ok)
				ok(self->m_channels);
		},
		[failed](const FacebookCommon::RequestError &apiError) mutable {
			if (!failed)
				return;
			failed(FacebookPlatform::makePlatformError(apiError, QStringLiteral("Failed to retrieve Facebook user information.")));
		});
}

void FacebookPlatform::setPageTargets(const QList<FacebookPageInfo> &pages)
{
	m_pageTargets.clear();
	for (const auto &page : pages)
		m_pageTargets.insert(page.id, page);
}

QString FacebookPlatform::pageAccessToken(const QString &pageId) const
{
	const auto pageIt = m_pageTargets.constFind(pageId);
	return pageIt == m_pageTargets.cend() ? QString{} : pageIt->accessToken;
}

QString FacebookPlatform::pageName(const QString &pageId) const
{
	const auto pageIt = m_pageTargets.constFind(pageId);
	return pageIt == m_pageTargets.cend() ? QString{} : pageIt->name;
}

void FacebookPlatform::requestPermissionList(FacebookCommon::PLSAPI requestType, const QStringList &permissions,
					     std::function<void(bool granted, const FacebookCommon::RequestError &error)> &&callback)
{
	const auto weakSelf = weak_from_this();
	const quint64 generation = m_prepareGeneration;
	const bool prepareRequest = requestType == FacebookCommon::PLSAPICheckTimelineLivingPermission || requestType == FacebookCommon::PLSAPICheckPageLivingPermission;
	PLSFaceBookRquest->checkPermission(requestType, m_accessToken, permissions,
					   [weakSelf, generation, prepareRequest, callback = std::move(callback)](bool granted, const QStringList &missingPermissionList,
														  const FacebookCommon::RequestError &apiError) mutable {
						   const auto self = weakSelf.lock();
						   if (pls_is_app_exiting() ||
						       (prepareRequest && (frontendStreamingEvent() != OBS_FRONTEND_EVENT_STREAMING_STARTING || (self && generation != self->m_prepareGeneration))))
							   return;
						   if (!self) {
							   if (callback)
								   callback(false, apiError);
							   return;
						   }
						   if (granted || missingPermissionList.isEmpty()) {
							   if (callback)
								   callback(granted, apiError);
							   return;
						   }

						   self->reauthorize(QApplication::activeWindow(), missingPermissionList, apiError.requestType,
								     [callback = std::move(callback)](bool success, const FacebookCommon::RequestError &error) mutable {
									     if (callback)
										     callback(success, error);
								     });
					   });
}

void FacebookPlatform::reauthorize(QWidget *parent, const QStringList &permissions, FacebookCommon::PLSAPI requestType,
				   std::function<void(bool success, const FacebookCommon::RequestError &error)> &&callback)
{
	const auto activeToken = m_accessToken;
	const auto weak = weak_from_this();
	auto completion = std::make_shared<std::function<void(bool, const FacebookCommon::RequestError &)>>(std::move(callback));
	const auto finish = [completion, requestType](bool success, FacebookCommon::RequestError error) {
		if (auto done = std::exchange(*completion, {})) {
			error.requestType = requestType;
			if (success)
				error.apiType = FacebookCommon::PLSAPIFacebookType::PLSFacebookSuccess;
			done(success, error);
		}
	};
	const auto rejected = [finish, requestType] {
		FacebookCommon::RequestError error{requestType, {}};
		error.apiType = FacebookCommon::PLSAPIFacebookType::PLSLivingPermissionReject;
		finish(false, error);
	};
	if (activeToken.isEmpty() || !facebookPlatformConfigured()) {
		rejected();
		return;
	}

	const auto checkGrant = [weak, activeToken, permissions, requestType, finish, rejected](const QString &accountId, const QString &grantedToken, const QString &grantedId) {
		if (accountId.isEmpty() || accountId != grantedId) {
			rejected();
			return;
		}
		PLSFaceBookRquest->checkPermission(requestType, grantedToken, permissions, [weak, activeToken, grantedToken, finish, rejected](bool granted, const QStringList &missing, const auto &error) {
			const auto self = weak.lock();
			if (!self || self->m_accessToken != activeToken || !missing.isEmpty()) {
				rejected();
				return;
			}
			if (granted) {
				self->m_accessToken = grantedToken;
				if (auto dashboard = pls_query_instance<IChannelDashboard>(IID::ChannelDashboard))
					dashboard->storePlatformState(self->id(), self->save());
			}
			finish(granted, error);
		});
	};
	const auto tokenReceived = [weak, activeToken, checkGrant, finish, rejected](bool success, const QString &token, const FacebookCommon::RequestError &error) {
		const auto self = weak.lock();
		if (!success) {
			finish(false, error);
			return;
		}
		if (!self || self->m_accessToken != activeToken) {
			rejected();
			return;
		}
		self->getAccountUserInfo(token, {}, [weak, activeToken, checkGrant, finish, rejected](const QString &grantedToken, const QString &, const QString &grantedId) {
			const auto platform = weak.lock();
			if (!platform || platform->m_accessToken != activeToken) {
				rejected();
				return;
			}
			const auto channel = std::dynamic_pointer_cast<FacebookChannel>(platform->getChannelById(FACEBOOK_MAIN_CHANNEL_ID));
			if (channel && !channel->profileId().isEmpty()) {
				checkGrant(channel->profileId(), grantedToken, grantedId);
				return;
			}
			// Older channel records may only contain the active token.
			PLSFaceBookRquest->getUserInfo(activeToken, [checkGrant, grantedToken, grantedId, finish](bool ok, const QString &, const QString &id, const auto &error) {
				if (ok)
					checkGrant(id, grantedToken, grantedId);
				else
					finish(false, error);
			});
		}, [finish](const auto &error) { finish(false, error); });
	};
	pls::authorizeChannel(parent, QUrl(CHANNEL_FACEBOOK_LOGIN_URL), CHANNEL_FACEBOOK_CLIENT_ID, permissions.join(QLatin1Char(',')),
			      {{QStringLiteral("auth_type"), QStringLiteral("rerequest")}}, [weak, activeToken, tokenReceived, rejected](const pls::ChannelAuthorizationResult &result) {
		const auto self = weak.lock();
		if (!self || self->m_accessToken != activeToken || !result.success) {
			rejected();
			return;
		}
		PLSFaceBookRquest->exchangeCode(result.code, result.redirectUri, tokenReceived);
	});
}

void FacebookPlatform::updateLiveVideo(const FacebookLiveInfoData &infoData, std::function<void(bool success, const FacebookCommon::RequestError &error)> &&callback)
{
	if (infoData.videoId.isEmpty() && infoData.liveId.isEmpty()) {
		if (callback)
			callback(false, {FacebookCommon::PLSAPIUpdateFacebookLiving, QStringLiteral("Facebook live video ID is empty."), false, QNetworkReply::NoError, {}, 0});
		return;
	}

	const bool isPage = infoData.isPage();
	const QString accessToken = isPage ? pageAccessToken(infoData.secondObjectId) : m_accessToken;
	if (accessToken.isEmpty()) {
		if (callback)
			callback(false, {FacebookCommon::PLSAPIUpdateFacebookLiving,
					 isPage ? QStringLiteral("Facebook page access token is empty.") : QStringLiteral("Facebook access token is empty."),
					 false,
					 QNetworkReply::NoError,
					 {},
					 0,
					 FacebookCommon::PLSAPIFacebookType::PLSFacebookInvalidAccessToken});
		return;
	}
	// Save must report authorization failures to the common expired-channel flow.
	// Permission reauthorization is intentionally limited to Timeline/Page menu clicks.
	const auto weakSelf = weak_from_this();
	PLSFaceBookRquest->updateFacebookLiving(accessToken, infoData, [weakSelf, infoData, callback = std::move(callback)](bool success, const FacebookCommon::RequestError &apiError) mutable {
		if (success) {
			if (const auto self = weakSelf.lock()) {
				const auto channels = self->getChannels();
				for (const auto &channel : channels) {
					if (const auto fbChannel = std::dynamic_pointer_cast<FacebookChannel>(channel))
						fbChannel->updateSettings([&infoData](auto &data) { data = infoData; });
				}
			}
		}
		if (callback)
			callback(success, apiError);
	});
}

void FacebookPlatform::createLiveVideo(const std::shared_ptr<FacebookChannel> &channel, std::function<void(bool)> &&callback)
{
	++m_prepareAlertGeneration;
	const quint64 generation = ++m_prepareGeneration;
	auto completion = std::make_shared<std::function<void(bool)>>(std::move(callback));
	auto finish = [completion](bool success) mutable {
		if (!completion || !*completion)
			return;
		auto currentCompletion = std::exchange(*completion, {});
		currentCompletion(success);
	};

	if (!channel || !channel->validateLiveInfo() || m_accessToken.isEmpty()) {
		finish(false);
		return;
	}

	FacebookLiveInfoData infoData = channel->getLiveInfoData();
	const bool isPage = infoData.isPage();
	QStringList permissionList;
	FacebookCommon::PLSAPI requestType = FacebookCommon::PLSAPICheckTimelineLivingPermission;
	if (isPage) {
		requestType = FacebookCommon::PLSAPICheckPageLivingPermission;
		permissionList = {QString::fromUtf8(page_show_list_permission), QString::fromUtf8(business_management_permission), QString::fromUtf8(pages_manage_posts_permission),
				  QString::fromUtf8(pages_read_engagement_permission), QString::fromUtf8(pages_read_user_content_permission)};
	} else {
		permissionList = {QString::fromUtf8(timeline_living_permission)};
		if (infoData.isTimelinePublic())
			permissionList << QString::fromUtf8(pages_read_user_content_permission) << QString::fromUtf8(pages_read_engagement_permission);
	}

	const auto weakSelf = weak_from_this();
	const std::weak_ptr<FacebookChannel> weakChannel = channel;
	requestPermissionList(requestType, permissionList, [weakSelf, weakChannel, infoData, isPage, generation, finish](bool granted, const FacebookCommon::RequestError &error) mutable {
		const auto self = weakSelf.lock();
		const auto currentChannel = weakChannel.lock();
		if (pls_is_app_exiting() || frontendStreamingEvent() != OBS_FRONTEND_EVENT_STREAMING_STARTING || (self && generation != self->m_prepareGeneration))
			return;
		if (!self || !currentChannel) {
			finish(false);
			return;
		}
		if (!granted) {
			self->handleCreateLiveVideoError(error, FacebookCommon::PLSAPIFacebookType::PLSRequestPermissionReject);
			finish(false);
			return;
		}

		if (!isPage) {
			self->startLiveVideo(currentChannel, infoData, finish);
			return;
		}

		const auto pageIt = self->m_pageTargets.constFind(infoData.secondObjectId);
		if (pageIt == self->m_pageTargets.cend() || pageIt->accessToken.isEmpty()) {
			finish(false);
			return;
		}
		infoData.secondObjectName = pageIt->name;
		self->startLiveVideo(currentChannel, infoData, finish);
	});
}

void FacebookPlatform::stopFacebookLiving(const FacebookLiveInfoData &infoData, std::function<void(bool)> &&callback)
{
	const QString liveVideoId = infoData.liveId.trimmed().isEmpty() ? infoData.videoId.trimmed() : infoData.liveId.trimmed();
	if (liveVideoId.isEmpty()) {
		if (callback)
			callback(false);
		return;
	}

	const bool isPage = infoData.isPage();
	const QString accessToken = isPage ? pageAccessToken(infoData.secondObjectId) : m_accessToken;
	if (accessToken.isEmpty()) {
		if (callback)
			callback(false);
		return;
	}
	const auto weakSelf = weak_from_this();
	PLSFaceBookRquest->stopFacebookLiving(accessToken, liveVideoId, [weakSelf, callback = std::move(callback)](bool success, const FacebookCommon::RequestError &error) mutable {
		if (!success && isTokenExpiredError(error)) {
			if (const auto self = weakSelf.lock()) {
				if (const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard))
					dashboard->handlePlatformTokenExpired(self->id(), pls::TokenExpiredSource::Other, mainWindow());
			}
		}
		if (callback)
			callback(success);
	});
}

FacebookLiveInfoData FacebookPlatform::currentLiveInfoData() const
{
	for (const auto &channel : m_channels) {
		const auto facebookChannel = std::dynamic_pointer_cast<FacebookChannel>(channel);
		if (!facebookChannel)
			continue;
		const auto &channelData = facebookChannel->getLiveInfoData();
		if (!channelData.liveId.isEmpty() || !channelData.videoId.isEmpty())
			return channelData;
	}

	FacebookLiveInfoData liveInfoData;
	return liveInfoData;
}

void FacebookPlatform::onAllPrepareLive(bool value)
{
	if (value)
		return;
	++m_prepareGeneration;
	if (!m_liveCreated)
		return;

	m_liveCreated = false;
	const auto liveInfoData = currentLiveInfoData();
	stopFacebookLiving(liveInfoData, [](bool) {});
}

void FacebookPlatform::onLiveEnded()
{
	++m_prepareGeneration;
	m_liveCreated = false;
	const auto liveInfoData = currentLiveInfoData();
	stopFacebookLiving(liveInfoData, [](bool) {});
}

void FacebookPlatform::startLiveVideo(const std::shared_ptr<FacebookChannel> &channel, const FacebookLiveInfoData &infoData, std::function<void(bool)> callback)
{
	const bool isPage = infoData.isPage();
	const FacebookCommon::PLSAPI requestType = isPage ? FacebookCommon::PLSAPIStartPageLiving : FacebookCommon::PLSAPIStartTimelineLiving;
	const QString itemId = isPage ? infoData.secondObjectId : QStringLiteral("me");
	const QString privacy = isPage ? QString{} : infoData.secondObjectId;
	const QString accessToken = isPage ? pageAccessToken(infoData.secondObjectId) : m_accessToken;
	if (accessToken.isEmpty()) {
		if (callback)
			callback(false);
		return;
	}
	const quint64 generation = m_prepareGeneration;
	const auto weakSelf = weak_from_this();
	const std::weak_ptr<FacebookChannel> weakChannel = channel;
	PLSFaceBookRquest->startLiving(requestType, itemId, privacy, accessToken, infoData,
				       [weakSelf, weakChannel, infoData, generation, callback = std::move(callback)](bool success, const QString &streamUrl, const QString &liveId,
														     const QString &videoId, const QString &shareLink,
														     const FacebookCommon::RequestError &error) mutable {
					       const auto self = weakSelf.lock();
					       const auto currentChannel = weakChannel.lock();
					       if (pls_is_app_exiting() || frontendStreamingEvent() != OBS_FRONTEND_EVENT_STREAMING_STARTING || (self && generation != self->m_prepareGeneration))
						       return;
					       if (!self || !currentChannel) {
						       if (callback)
							       callback(false);
						       return;
					       }

					       if (!success) {
						       self->handleCreateLiveVideoError(error, FacebookCommon::PLSAPIFacebookType::PLSUpdateLiveInfoFailed);
						       if (callback)
							       callback(false);
						       return;
					       }

					       currentChannel->updateSettings([infoData, liveId, videoId, shareLink, streamUrl](auto &data) {
						       data = infoData;
						       data.liveId = liveId;
						       data.videoId = videoId;
						       data.shareLink = shareLink;
						       const QPair<QString, QString> streamParts = splitFacebookStreamUrl(streamUrl);
						       data.streamUrl = streamParts.first;
						       data.streamKey = streamParts.second;
					       });
					       self->m_liveCreated = true;
					       if (callback)
						       callback(true);
				       });
}

void FacebookPlatform::handleCreateLiveVideoError(const FacebookCommon::RequestError &error, FacebookCommon::PLSAPIFacebookType fallbackType) const
{
	const auto weakSelf = weak_from_this();
	const quint64 generation = m_prepareAlertGeneration;
	pls_async_call_mt(PLSFaceBookRquest, [weakSelf, generation, error] {
		const auto self = weakSelf.lock();
		if (!self || generation != self->m_prepareAlertGeneration)
			return;
		pls_check_app_exiting();

		if (isTokenExpiredError(error)) {
			if (const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard))
				dashboard->handlePlatformTokenExpired(self->id(), pls::TokenExpiredSource::ClickGoLive, mainWindow());
			return;
		}

		const QJsonObject root = QJsonDocument::fromJson(error.data).object();
		const QJsonObject apiError = root.value(QStringLiteral("error")).toObject();
		const QJsonObject errorObject = apiError.isEmpty() ? root : apiError;
		const int errorCode = errorObject.value(QStringLiteral("code")).toInt();
		const bool quotaExceeded = errorCode == FACEBOOK_API_ERROR_USER_TOO_MANY_CALLS || errorCode == FACEBOOK_API_ERROR_PAGE_USER_TOKEN_LIMIT ||
					   errorCode == FACEBOOK_API_ERROR_APPLICATION_LIMIT_REACHED || errorCode == FACEBOOK_API_ERROR_CALLS_EXCEEDED_RATE_LIMIT ||
					   errorCode == FACEBOOK_API_ERROR_PAGE_ACCESS_TOKEN_LIMIT;
		if (quotaExceeded) {
			const QByteArray errorCodeText = QByteArray::number(errorCode);
			PLS_LOGEX(PLS_LOG_ERROR, MODULE_PlatformService, {{"type", "Alert"}, {"alertDesc", "APIQuotaExceed"}, {"platformName", "Facebook"}, {"errCode", errorCodeText}},
				  "Facebook API quota exceeded while creating live video");
		}

		QString message = FacebookCommon::handleRequestFunctionType(error.apiType);
		if (message.isEmpty())
			message = moduleText("LiveInfo.live.common.error", "Failed to update the live information.");
		pls_alert_view(mainWindow(), moduleText("facebook.alert.title", "Alert"), message, {{QDialogButtonBox::Ok, moduleText("facebook.alert.ok", "OK")}}, QDialogButtonBox::Ok);
	});
}

} // namespace pls
