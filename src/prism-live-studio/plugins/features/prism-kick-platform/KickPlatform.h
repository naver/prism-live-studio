/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <ILivePlatform.h>
#include <QHash>
#include <QJsonObject>
#include <QPointer>
#include <memory>
#include <set>
#include "KickApi.h"

namespace pls {
enum class TokenExpiredSource;
}

class KickChatController;
class KickLoginDialog;

struct KickLiveInfoResult {
	bool success = false;
	bool tokenExpired = false;
	QString errorMessage;
};

class KickPlatform final : public pls::ILivePlatform {
	ENABLE_SHARED_FROM_THIS(KickPlatform)
public:
	KickPlatform();
	~KickPlatform() override;
	pls::PlatformId id() const override;
	QString displayName() const override;
	QStringList syncName() const override;
	QString addChannelCardIcon(const QString &, pls::IOBSThemeAPIPtr) const override;
	QIcon channelIcon(bool isError = false) const override;
	void login(pls::PlatformLoginSource source, QWidget *parent, std::function<void()> &&loading, std::function<void(pls::PlatformLoginResult)> &&ok,
		   std::function<void(pls::PlatformLoginError)> &&failed) override;
	void logout() override;
	bool apply(const pls::PlatformState &data) override;
	pls::PlatformState save() const override;
	pls::ILiveChannels getChannels() const override;
	pls::ILiveChannelPtr getChannelById(const QString &channelId) const override;
	void refreshChannels(std::function<void(const pls::ILiveChannels &)> &&ok, std::function<void(const pls::PlatformError &)> &&failed) override;
	void deactivateAppliedData() override;
	void prepareFrontendExit();
	bool needsLogin(pls::PlatformLoginSource source) const override;
	QString accessToken() const;
	void prepareChannel(const QString &id, std::function<void(QString, QString)> completed);
	void searchCategories(const QString &query, std::function<void(QList<KickCategory>, KickLiveInfoResult)> completed);
	void updateLiveInfo(const QString &id, const QString &title, const QString &categoryId, const QString &categoryName, const QString &thumbnailUrl,
			    std::function<void(KickLiveInfoResult)> completed);
	void refreshLiveInfo(const QString &id, std::function<void(KickLiveInfoResult)> completed);

private:
	void handleAuthorizationCode(const QString &code, const QString &verifier, quint64 generation, QPointer<KickLoginDialog> loginDialog,
				    std::function<void(pls::PlatformLoginResult)> ok, std::function<void(pls::PlatformLoginError)> failed);
	bool isCurrentLoginAttempt(quint64 generation, const QPointer<KickLoginDialog> &loginDialog) const;
	void loadChannels(const QJsonObject &token, quint64 generation, QPointer<KickLoginDialog> loginDialog, std::function<void(pls::PlatformLoginResult)> ok,
			  std::function<void(pls::PlatformLoginError)> failed);
	void refreshToken(std::function<void(bool, bool, const KickApiError &)> completed);
	void finishTokenRefresh(bool success, bool tokenExpired = false, const KickApiError &error = {});
	void showServerErrorForCurrentRefresh(const KickApiError &error, quint64 generation);
	void notifyTokenExpired(pls::TokenExpiredSource source);
	static void notifyTokenExpiredIfCurrent(const std::weak_ptr<KickPlatform> &weak, quint64 generation, pls::TokenExpiredSource source);
	void commitChannels(const QList<pls::PlatformChannelData> &data);
	std::shared_ptr<KickApi> m_api;
	std::shared_ptr<KickChatController> m_chat;
	QJsonObject m_token;
	pls::ILiveChannels m_channels;
	QList<pls::PlatformChannelData> m_channelData;
	QList<std::function<void(bool, bool, const KickApiError &)>> m_refreshWaiters;
	std::set<pls::TokenExpiredSource> m_tokenExpiredNotifiedSources;
	int m_refreshWaiterDispatchDepth = 0;
	bool m_serverErrorNotifiedDuringRefreshDispatch = false;
	QHash<quint64, std::function<void()>> m_channelRefreshCancellations;
	QHash<quint64, std::function<void(QString, QString)>> m_prepareWaiters;
	QHash<quint64, std::function<void()>> m_liveInfoUpdateCancellations;
	QHash<quint64, std::function<void(KickLiveInfoResult)>> m_liveInfoRefreshCancellations;
	QPointer<KickLoginDialog> m_loginDialog;
	quint64 m_generation = 0;
	quint64 m_nextChannelRefreshId = 0;
	quint64 m_nextPrepareId = 0;
	quint64 m_nextLiveInfoUpdateId = 0;
	quint64 m_nextLiveInfoRefreshId = 0;
	bool m_refreshInFlight = false;
	bool m_loggedIn = false;
};
