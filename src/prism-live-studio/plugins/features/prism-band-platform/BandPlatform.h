/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PRISM_BAND_PLATFORM_H
#define PRISM_BAND_PLATFORM_H

#include <functional>
#include <memory>
#include <optional>

#include <QJsonObject>
#include <QPointer>

#include <ILivePlatform.h>

#include "BandApi.h"

class QDialog;

using BandApiErrorCallback = std::function<void(const BandApiError &)>;

class BandPlatform final : public pls::ILivePlatform {
	ENABLE_SHARED_FROM_THIS(BandPlatform)

public:
	BandPlatform();
	~BandPlatform() override;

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
	void deactivateAppliedData() override;
	bool needsLogin(pls::PlatformLoginSource source) const override;

	static pls::PlatformError makePlatformError(const BandApiError &error, const QString &operation = {});

private:
	struct TokenState {
		QString accessToken;
		QString refreshToken;
		QString tokenType = QStringLiteral("Bearer");
		qint64 expiresIn = 0;
		qint64 createdAtMs = 0;
		qint64 validUntilMs = 0;

		bool isValid() const;
		QJsonObject toJson() const;
		static std::optional<TokenState> fromJson(const QJsonObject &json);
	};

	struct LoginCompletion {
		std::function<void(pls::PlatformLoginResult)> ok;
		std::function<void(pls::PlatformLoginError)> failed;
		std::function<void()> onChannelListLoading;
		bool completed = false;
	};

	void openLoginBrowser(QWidget *parent, quint64 generation, const std::shared_ptr<LoginCompletion> &completion);
	void completeLoginWithCode(const QString &code, quint64 generation, const std::shared_ptr<LoginCompletion> &completion);
	void loadChannelsWithToken(const TokenState &token, quint64 generation, std::function<void(pls::PlatformLoginResult)> ok,
					  std::function<void(pls::PlatformLoginError)> failed,
					  bool allowRefresh, std::function<void()> onChannelListLoading = {});
	void loadChannelsForRefresh(std::function<void(const pls::ILiveChannels &channels)> &&ok,
						 std::function<void(const pls::PlatformError &err)> &&failed, bool allowRefresh);
	void requestBands(const TokenState &token, quint64 generation, std::function<void(const QList<pls::PlatformChannelData> &)> ok,
				  BandApiErrorCallback failed, bool allowRefresh);
	void refreshAccessToken(std::function<void(bool)> completed);
	void finishRefreshWaiters(bool success);
	void commitChannels(const QList<pls::PlatformChannelData> &data);
	void closeLoginBrowser();

	std::shared_ptr<BandApi> m_api;
	TokenState m_token;
	pls::ILiveChannels m_channels;
	QList<pls::PlatformChannelData> m_channelData;
	QPointer<QDialog> m_loginBrowser;
	QList<std::function<void(bool)>> m_refreshWaiters;
	quint64 m_requestGeneration = 0;
	bool m_refreshInFlight = false;
	bool m_loggedIn = false;
};

#endif // PRISM_BAND_PLATFORM_H
