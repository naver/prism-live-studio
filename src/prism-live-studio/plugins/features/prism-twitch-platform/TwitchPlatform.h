/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PRISM_TWITCH_PLATFORM_H
#define PRISM_TWITCH_PLATFORM_H

#include <functional>
#include <memory>
#include <optional>

#include <QCache>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QPixmap>
#include <QSet>
#include <QSize>

#include <ILivePlatform.h>

#include "TwitchApi.h"
#include "TwitchPrepareLiveUtils.h"

class TwitchChatController;
class TwitchChannel;

struct TwitchCategory {
	QString id;
	QString name;
	QString boxArtUrl;
};

struct TwitchContentClassificationLabel {
	QString id;
	QString name;
	QString description;
};

struct TwitchLiveInfoState {
	QString title;
	TwitchCategory category;
	QString broadcasterLanguage;
	QStringList tags;
	QStringList contentClassificationLabelIds;
	bool brandedContent = false;
};

struct TwitchLiveInfoBundle {
	TwitchLiveInfoState liveInfo;
	QList<TwitchContentClassificationLabel> contentClassificationLabels;
};

struct TwitchPreparedLiveData {
	QString streamServer;
	QString streamKey;
	QString title;
};

using TwitchLiveInfoCallback = std::function<void(const TwitchLiveInfoBundle &)>;
using TwitchCategorySearchCallback = std::function<void(const QList<TwitchCategory> &)>;
using TwitchOperationCallback = std::function<void()>;
using TwitchErrorCallback = std::function<void(const TwitchApiError &)>;
using TwitchPixmapCallback = std::function<void(const QPixmap &)>;
using TwitchPrepareLiveCallback = std::function<void(const TwitchPreparedLiveData &)>;

class TwitchPlatform final : public pls::ILivePlatform {
	ENABLE_SHARED_FROM_THIS(TwitchPlatform)

public:
	TwitchPlatform();
	~TwitchPlatform() override;

	pls::PlatformId id() const override;
	QString displayName() const override;
	QStringList syncName() const override;
	QIcon channelIcon(bool isError = false) const override;
	QString addChannelCardIcon(const QString &platformKey, pls::IOBSThemeAPIPtr theme) const override;

	void login(pls::PlatformLoginSource source, QWidget *parent, std::function<void()> &&onChannelListLoading,
		   std::function<void(pls::PlatformLoginResult)> &&ok,
		   std::function<void(pls::PlatformLoginError)> &&failed) override;
	void logout() override;

	bool apply(const pls::PlatformState &data) override;
	pls::PlatformState save() const override;

	pls::ILiveChannels getChannels() const override;
	pls::ILiveChannelPtr getChannelById(const QString &channelId) const override;

	void refreshChannels(std::function<void(const pls::ILiveChannels &channels)> &&ok,
			     std::function<void(const pls::PlatformError &err)> &&failed) override;

	pls::DashboardActivationPolicy dashboardChannelActivePolicy(const pls::ILiveChannelPtr &channel) const override;
	void resetTemporaryDataForChannelRefresh() override;
	void deactivateAppliedData() override;

	QString channelLogin(const QString &channelId) const;
	void prepareChannelLive(const QString &channelId, TwitchPrepareLiveCallback ok, TwitchErrorCallback failed);
	void refreshChannelMetadata(const QString &channelId, std::function<void(bool)> &&done = {});
	void loadLiveInfo(const QString &channelId, const QString &locale, TwitchLiveInfoCallback ok,
			  TwitchErrorCallback failed);
	void searchCategories(const QString &query, int first, TwitchCategorySearchCallback ok,
			      TwitchErrorCallback failed);
	void saveLiveInfo(const QString &channelId, const TwitchLiveInfoState &liveInfo, TwitchOperationCallback ok,
			  TwitchErrorCallback failed);
	void loadCategoryCover(const QString &boxArtUrl, const QSize &size, TwitchPixmapCallback ok,
			       TwitchErrorCallback failed);
	void downloadIngestServers();
	quint64 registerLiveInfoSession(TwitchErrorCallback invalidated);
	void closeLiveInfoSession(quint64 sessionId);
	void cancelCategorySearch();
	void prepareFrontendExit();

	bool validateLiveInfoForChannel(const QString &channelId) const;
	QString getLiveTitle(const QString &channelId) const;
	void setLiveInfoError(const QString &channelId, bool hasError);
	bool hasLiveInfoError(const QString &channelId) const;

private:
	enum class RequestScope {
		Channels,
		LiveInfo,
		CategorySearch,
		CategoryCover,
		PrepareLive,
	};

	struct TokenState {
		QString accessToken;
		QString refreshToken;
		QString tokenType = QStringLiteral("Bearer");
		qint64 expiresIn = 0;
		qint64 createTimeMs = 0;
		qint64 validUntilMs = 0;

		bool isValid() const;
		QJsonObject toJson() const;
		static std::optional<TokenState> fromJson(const QJsonObject &json,
							  const TokenState *fallback = nullptr);
	};

	struct TokenRefreshWaiter {
		RequestScope scope = RequestScope::LiveInfo;
		quint64 generation = 0;
		std::function<void()> ok;
		TwitchErrorCallback failed;
	};

	struct PrepareLiveCompletion {
		quint64 generation = 0;
		TwitchPrepareLiveCallback ok;
		TwitchErrorCallback failed;
		bool completed = false;
	};

	void loginWithCode(QWidget *parent, quint64 generation, const QString &code, std::function<void()> &&onChannelListLoading,
			   std::function<void(pls::PlatformLoginResult)> &&ok,
			   std::function<void(pls::PlatformLoginError)> &&failed);
	void loginWithToken(QWidget *parent, quint64 generation, const QString &tokenType, const QString &accessToken,
			    const QString &refreshToken, qint64 expiresIn,
			    std::function<void()> &&onChannelListLoading,
			    std::function<void(pls::PlatformLoginResult)> &&ok,
			    std::function<void(pls::PlatformLoginError)> &&failed);
	void requestChannelsWithToken(const TokenState &token, quint64 generation,
				      std::function<void(const pls::PlatformState &)> &&ok,
				      std::function<void(const TwitchApiError &)> &&failed);
	void requestCredentialChannels(const TokenState &token, quint64 generation, bool allowRefresh,
				       std::function<void(const pls::PlatformState &)> ok,
				       std::function<void(const TwitchApiError &)> failed);
	void refreshCredentialToken(const TokenState &token, quint64 generation,
				    std::function<void(const pls::PlatformState &)> ok,
				    std::function<void(const TwitchApiError &)> failed);
	bool commitState(const pls::PlatformState &data);
	void startChatForCurrentChannel();
	void loadLiveInfoImpl(const QString &channelId, const QString &locale, quint64 generation, bool allowRefresh,
			      const std::shared_ptr<TwitchLiveInfoCallback> &ok,
			      const std::shared_ptr<TwitchErrorCallback> &failed);
	void searchCategoriesImpl(const QString &query, int first, quint64 generation, bool allowRefresh,
				  const std::shared_ptr<TwitchCategorySearchCallback> &ok,
				  const std::shared_ptr<TwitchErrorCallback> &failed);
	void saveLiveInfoImpl(const QString &channelId, const TwitchLiveInfoState &liveInfo, quint64 generation,
			      bool allowRefresh, const std::shared_ptr<TwitchOperationCallback> &ok,
			      const std::shared_ptr<TwitchErrorCallback> &failed);
	void refreshAccessToken(RequestScope scope, quint64 generation, std::function<void()> ok,
				TwitchErrorCallback failed);
	void beginPrepareChannelLive(const QString &channelId, TwitchPrepareLiveCallback ok,
				     TwitchErrorCallback failed);
	void validatePrepareLiveToken(const QString &channelId, quint64 generation);
	void requestPrepareLiveStreamKey(const QString &channelId, quint64 generation);
	void requestPrepareLiveIngestServer(const QString &channelId, quint64 generation,
					    const QString &streamKey);
	void requestPrepareLiveMetadata(const QString &channelId, quint64 generation, const QString &streamServer,
					const QString &streamKey);
	void finishPrepareLiveSuccess(quint64 generation, const TwitchPreparedLiveData &data);
	void finishPrepareLiveFailure(quint64 generation, const TwitchApiError &error);
	void cancelPrepareLiveRequests(bool notifyConsumer);
	void requestTokenRefresh(const TokenState &baseToken, quint64 baseRevision);
	void finishTokenRefreshSuccess(const TokenState &baseToken, quint64 baseRevision, const QJsonObject &response);
	void finishTokenRefreshFailure(quint64 baseRevision, TwitchApiError error);
	void drainTokenRefreshWaiters(const std::optional<TwitchApiError> &error);
	void resetTokenRefresh();
	void persistDashboardState() const;
	bool isScopeCurrent(RequestScope scope, quint64 generation) const;
	void trackRequest(RequestScope scope, TwitchApi::RequestId requestId);
	void untrackRequest(RequestScope scope, TwitchApi::RequestId requestId);
	void abortScopeRequests(RequestScope scope);
	void cancelLiveInfoRequests(bool notifyConsumer);
	void invalidateLiveInfoSession();
	void updateLiveInfoCache(const QString &channelId, const TwitchLiveInfoState &liveInfo);
	void showApiError(QWidget *parent, const TwitchApiError &error) const;
	void showMessage(QWidget *parent, const QString &key, const QString &fallback) const;
	static pls::PlatformError makePlatformError(const TwitchApiError &error, bool handled);
	static pls::PlatformLoginError makeLoginError(const TwitchApiError &error, bool handled);

	std::shared_ptr<TwitchApi> m_api;
	std::shared_ptr<TwitchChatController> m_chat;
	TokenState m_token;
	pls::ILiveChannels m_channels;
	QList<pls::PlatformChannelData> m_channelData;
	QHash<QString, TwitchLiveInfoBundle> m_liveInfoByChannelId;
	QSet<QString> m_liveInfoErrorChannelIds;
	QSet<TwitchApi::RequestId> m_liveInfoRequestIds;
	QSet<TwitchApi::RequestId> m_categorySearchRequestIds;
	QSet<TwitchApi::RequestId> m_categoryCoverRequestIds;
	QSet<TwitchApi::RequestId> m_prepareLiveRequestIds;
	twitch_prepare_live::GenerationGate m_prepareLiveGate;
	quint64 m_prepareAlertGeneration = 0;
	QCache<QString, QPixmap> m_categoryCoverCache;
	std::shared_ptr<TwitchErrorCallback> m_activeLiveInfoFailure;
	std::shared_ptr<PrepareLiveCompletion> m_activePrepareLiveCompletion;
	TwitchErrorCallback m_liveInfoSessionInvalidated;
	QList<TokenRefreshWaiter> m_tokenRefreshWaiters;
	TwitchApi::RequestId m_tokenRefreshRequestId = TwitchApi::InvalidRequestId;
	quint64 m_requestGeneration = 0;
	quint64 m_liveInfoGeneration = 0;
	quint64 m_categorySearchGeneration = 0;
	quint64 m_categoryCoverGeneration = 0;
	quint64 m_activeLiveInfoGeneration = 0;
	quint64 m_liveInfoSessionId = 0;
	quint64 m_nextLiveInfoSessionId = 0;
	quint64 m_tokenRevision = 0;
	bool m_tokenRefreshInFlight = false;
	bool m_loggedIn = false;
	bool m_destroying = false;
};

#endif // PRISM_TWITCH_PLATFORM_H
