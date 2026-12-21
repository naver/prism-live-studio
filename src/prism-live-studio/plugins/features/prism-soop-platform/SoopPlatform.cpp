/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "SoopPlatform.h"
#include "SoopLiveInfo.h"

#include <libutils-api.h>
#include <obs-frontend-api.h>
#include <obs-module.h>

#include <QUrl>

namespace {
class SoopChannel final : public pls::ILiveChannel {
public:
	SoopChannel(std::weak_ptr<pls::ILivePlatform> platform, const pls::PlatformChannelData &data) : m_platform(std::move(platform)), m_id(data.id), m_name(data.name) {}

	QString id() const override { return m_id; }
	QString name() const override { return m_name; }
	pls::ILivePlatformPtr platform() const override { return m_platform.lock(); }
	QString sharedUrl() const override { return {}; }
	QString getTitle() const override { return {}; }
	QString getStreamUrl() const override { return currentSoopDestination().server; }
	QString getStreamKey() const override { return currentSoopDestination().key; }
	QString getStreamProtocol() const override { return QUrl(getStreamUrl()).scheme().toUpper(); }
	bool validateLiveInfo() const override { return !getStreamUrl().isEmpty(); }
	bool isSupportedVideoCodec(const QString &codec) const override { return codec.compare(QStringLiteral("h264"), Qt::CaseInsensitive) == 0; }
	bool isSupportedAudioCodec(const QString &codec) const override { return codec.compare(QStringLiteral("aac"), Qt::CaseInsensitive) == 0; }

	void onPrepareLive(std::function<void(bool)> &&callback) override
	{
		if (callback)
			pls_async_call_mt([callback = std::move(callback)] { callback(!currentSoopDestination().server.isEmpty()); });
	}

	PLSLiveInfo *createLiveInfo(QWidget *parent) override
	{
		const auto soop = platform();
		return soop ? new SoopLiveInfo(soop, parent) : nullptr;
	}

	QList<pls::ChannelMenuAction> extraMenuActions() const override
	{
		return {{QString::fromUtf8(obs_module_text("Soop.StreamSettings")), [weak = m_platform] {
				 if (const auto soop = weak.lock())
					 showSoopSettings(static_cast<QWidget *>(obs_frontend_get_main_window()), soop);
			 }}};
	}

private:
	std::weak_ptr<pls::ILivePlatform> m_platform;
	QString m_id;
	QString m_name;
};
}

QIcon SoopPlatform::channelIcon(bool isError) const
{
	return QIcon(isError ? QStringLiteral("prism-platform:images/Dark/channel-dashboard/multistream-disable.svg")
			     : QStringLiteral("prism-platform:images/Dark/channel-dashboard/multistream-normal.svg"));
}

QString SoopPlatform::addChannelCardIcon(const QString &, pls::IOBSThemeAPIPtr theme) const
{
	return theme && theme->isLight() ? QStringLiteral("prism-platform:images/Light/channel-dashboard/multistream-normal.svg")
					 : QStringLiteral("prism-platform:images/Dark/channel-dashboard/multistream-normal.svg");
}

void SoopPlatform::login(pls::PlatformLoginSource source, QWidget *parent, std::function<void()> &&onChannelListLoading, std::function<void(pls::PlatformLoginResult)> &&ok,
			 std::function<void(pls::PlatformLoginError)> &&failed)
{
	if (source != pls::PlatformLoginSource::User || !showSoopSettings(parent, shared_from_this())) {
		if (failed)
			failed({true, {}});
		return;
	}
	if (onChannelListLoading)
		onChannelListLoading();
	if (ok)
		ok({{}, {{QStringLiteral("soop"), displayName(), {}}}});
}

bool SoopPlatform::apply(const pls::PlatformState &state)
{
	if (state.channels.size() != 1)
		return false;
	const auto &data = state.channels.front();
	if (data.id.trimmed().isEmpty() || data.name.trimmed().isEmpty())
		return false;
	m_channel = std::make_shared<SoopChannel>(weak_from_this(), data);
	return true;
}

pls::PlatformState SoopPlatform::save() const
{
	pls::PlatformState state;
	if (m_channel)
		state.channels.append({m_channel->id(), m_channel->name(), {}});
	return state;
}

pls::ILiveChannels SoopPlatform::getChannels() const
{
	return m_channel ? pls::ILiveChannels{m_channel} : pls::ILiveChannels{};
}

pls::ILiveChannelPtr SoopPlatform::getChannelById(const QString &channelId) const
{
	return m_channel && m_channel->id() == channelId ? m_channel : nullptr;
}

void SoopPlatform::refreshChannels(std::function<void(const pls::ILiveChannels &)> &&ok, std::function<void(const pls::PlatformError &)> &&)
{
	if (ok)
		ok(getChannels());
}
