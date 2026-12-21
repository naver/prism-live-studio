/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <ILivePlatform.h>

class SoopPlatform final : public pls::ILivePlatform {
public:
	pls::PlatformId id() const override { return pls::PlatformId::Soop; }
	QString displayName() const override { return QStringLiteral("SOOP"); }
	QStringList syncName() const override { return {getEnumName(), QStringLiteral("afreecaTV")}; }
	QIcon channelIcon(bool isError) const override;
	QString addChannelCardIcon(const QString &platformKey, pls::IOBSThemeAPIPtr theme) const override;

	void login(pls::PlatformLoginSource source, QWidget *parent, std::function<void()> &&onChannelListLoading, std::function<void(pls::PlatformLoginResult)> &&ok,
		   std::function<void(pls::PlatformLoginError)> &&failed) override;
	void logout() override { m_channel.reset(); }
	bool apply(const pls::PlatformState &state) override;
	pls::PlatformState save() const override;
	pls::ILiveChannels getChannels() const override;
	pls::ILiveChannelPtr getChannelById(const QString &channelId) const override;
	void refreshChannels(std::function<void(const pls::ILiveChannels &)> &&ok, std::function<void(const pls::PlatformError &)> &&failed) override;
	void deactivateAppliedData() override { logout(); }
	bool needsLogin(pls::PlatformLoginSource source) const override { return source == pls::PlatformLoginSource::User && !m_channel; }

private:
	pls::ILiveChannelPtr m_channel;
};
