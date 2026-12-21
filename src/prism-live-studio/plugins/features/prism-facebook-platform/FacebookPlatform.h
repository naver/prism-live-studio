/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef FACEBOOKPLATFORM_H
#define FACEBOOKPLATFORM_H

#include <ILivePlatform.h>
#include "PLSAPIFacebook.h"
#include <QHash>

namespace pls {

class FacebookChannel;

class FacebookPlatform : public ILivePlatform {
	ENABLE_SHARED_FROM_THIS(FacebookPlatform)

public:
	FacebookPlatform();
	~FacebookPlatform() override = default;

	// ILivePlatform interface
	PlatformId id() const override { return PlatformId::Facebook; }
	QString displayName() const override { return QStringLiteral("Facebook"); }
	QStringList syncName() const override { return {QStringLiteral("Facebook")}; }
	QIcon channelIcon(bool isError = false) const override;
	QString addChannelCardIcon(const QString &platformKey, pls::IOBSThemeAPIPtr theme) const override;

	void login(PlatformLoginSource source, QWidget *parent, std::function<void()> &&onChannelListLoading, std::function<void(PlatformLoginResult)> &&ok,
		   std::function<void(PlatformLoginError)> &&failed) override;
	void logout() override;
	bool apply(const PlatformState &data) override;
	PlatformState save() const override;

	ILiveChannels getChannels() const override { return m_channels; }
	ILiveChannelPtr getChannelById(const QString &channelId) const override;
	void refreshChannels(std::function<void(const ILiveChannels &channels)> &&ok, std::function<void(const PlatformError &err)> &&failed) override;
	void setPageTargets(const QList<FacebookPageInfo> &pages);
	QString pageAccessToken(const QString &pageId) const;
	QString pageName(const QString &pageId) const;
	void requestPermissionList(FacebookCommon::PLSAPI requestType, const QStringList &permissions,
						 std::function<void(bool granted, const FacebookCommon::RequestError &error)> &&callback);
	void updateLiveVideo(const FacebookLiveInfoData &infoData,
					 std::function<void(bool success, const FacebookCommon::RequestError &error)> &&callback);
	void createLiveVideo(const std::shared_ptr<FacebookChannel> &channel, std::function<void(bool)> &&callback);
	void onAllPrepareLive(bool value);
	void onLiveEnded();
	void reauthorize(QWidget *parent, const QStringList &permissions, FacebookCommon::PLSAPI requestType,
			 std::function<void(bool success, const FacebookCommon::RequestError &error)> &&callback);
	pls::DashboardActivationPolicy dashboardChannelActivePolicy(const ILiveChannelPtr &) const override;
	void deactivateAppliedData() override {}

	QString accessToken() const { return m_accessToken; }

private:
	using TokenFlowSuccess = std::function<void(const QString &accessToken, const QString &name, const QString &userId)>;
	using TokenFlowFailure = std::function<void(const FacebookCommon::RequestError &error)>;

	bool updateChannelList(const QList<PlatformChannelData> &channels);
	static PlatformError makePlatformError(const FacebookCommon::RequestError &apiError, const QString &message);
	static PlatformError makePlatformError(const QString &message);
	static PlatformLoginError makePlatformLoginError(const FacebookCommon::RequestError &apiError, const QString &message);
	void processLoginToken(const QString &accessToken, std::function<void()> &&onChannelListLoading, std::function<void(PlatformLoginResult)> &&ok,
			       std::function<void(PlatformLoginError)> &&failed);
	void getAccountUserInfo(const QString &accessToken, std::function<void()> &&onChannelListLoading, TokenFlowSuccess &&success, TokenFlowFailure &&failure);
	void startLiveVideo(const std::shared_ptr<FacebookChannel> &channel, const FacebookLiveInfoData &infoData, std::function<void(bool)> callback);
	void stopFacebookLiving(const FacebookLiveInfoData &infoData, std::function<void(bool)> &&callback);
	FacebookLiveInfoData currentLiveInfoData() const;
	void handleCreateLiveVideoError(const FacebookCommon::RequestError &error, FacebookCommon::PLSAPIFacebookType fallbackType) const;

private:
	QString m_accessToken;
	ILiveChannels m_channels;
	QHash<QString, FacebookPageInfo> m_pageTargets;
	bool m_liveCreated = false;
	quint64 m_prepareAlertGeneration = 0;
	quint64 m_prepareGeneration = 0;
};

} // namespace pls

#endif // FACEBOOKPLATFORM_H
