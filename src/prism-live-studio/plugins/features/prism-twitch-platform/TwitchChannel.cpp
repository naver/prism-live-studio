/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "TwitchChannel.h"
#include "TwitchConfig.h"

#include "TwitchLiveInfoWidget.h"
#include "TwitchPlatform.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QThread>
#include <QUrl>

#include <IChannelDashboard.h>
#include <FrontendStreamingState.h>
#include <InstanceManager.h>
#include <libprism.h>
#include <PLSVideoConfig.h>
#include <obs.h>
#include <pls-net-url.hpp>

namespace {
using PrepareCallbackPtr = std::shared_ptr<std::function<void(bool)>>;

void completePrepare(const PrepareCallbackPtr &callback, bool success)
{
	if (!callback || !*callback)
		return;

	auto completion = std::move(*callback);
	*callback = {};
	pls_async_call_mt([completion = std::move(completion), success] {
		if (completion)
			completion(success);
	});
}
} // namespace

TwitchChannel::TwitchChannel(std::weak_ptr<TwitchPlatform> platform, const pls::PlatformChannelData &data) : m_platform(std::move(platform))
{
	updateBasicData(data);
}

pls::IID TwitchChannel::iid() const
{
	return pls::IID::LiveChannel;
}

QString TwitchChannel::id() const
{
	return m_id;
}

QString TwitchChannel::name() const
{
	return m_name;
}

pls::ILivePlatformPtr TwitchChannel::platform() const
{
	return m_platform.lock();
}

PLSLiveInfo *TwitchChannel::createLiveInfo(QWidget *parent)
{
	auto twitch = m_platform.lock();
	if (!twitch)
		return nullptr;
	return new TwitchLiveInfoWidget(twitch, m_id, parent);
}

bool TwitchChannel::validateLiveInfo() const
{
	if (auto platform = m_platform.lock())
		return platform->validateLiveInfoForChannel(m_id);
	return !m_title.trimmed().isEmpty();
}

QString TwitchChannel::sharedUrl() const
{
	const QString origin = pls::platform_url::configured(g_plsTwitchApiHostUrl);
	if (origin.isEmpty())
		return {};
	const QUrl originUrl(origin, QUrl::StrictMode);
	const QUrl restoredUrl(m_shareUrl, QUrl::StrictMode);
	if (pls::platform_url::isHttps(restoredUrl) && restoredUrl.host() == originUrl.host() && restoredUrl.port() == originUrl.port())
		return m_shareUrl;
	return m_login.isEmpty() ? QString{} : pls::platform_url::configured(origin + QStringLiteral("/") + QString::fromUtf8(QUrl::toPercentEncoding(m_login)));
}

QList<pls::ChannelMenuAction> TwitchChannel::extraMenuActions() const
{
	const QString url = pls::platform_url::expanded(g_plsTwitchDashboardUrl, m_login);
	if (url.isEmpty())
		return {};
	const char *text = obs_module_text("Twitch.Menu.GoToTwitch");
	const QString menuText = (text && *text) ? QString::fromUtf8(text) : QStringLiteral("Go to Twitch");
	return {{menuText, [url]() { QDesktopServices::openUrl(QUrl(url)); }}};
}

void TwitchChannel::onPrepareLive(std::function<void(bool)> &&callback)
{
	const quint64 generation = m_prepareGate.begin();
	m_streamServer.clear();
	m_streamKey.clear();

	const auto completion = std::make_shared<std::function<void(bool)>>(std::move(callback));
	const auto twitch = m_platform.lock();
	if (!twitch) {
		m_prepareGate.tryComplete(generation);
		completePrepare(completion, false);
		return;
	}

	const auto weakSelf = weak_from_this();
	twitch->prepareChannelLive(
		m_id,
		[weakSelf, generation, completion](const TwitchPreparedLiveData &prepared) {
			const auto channel = std::dynamic_pointer_cast<TwitchChannel>(weakSelf.lock());
			if (!channel || !channel->m_prepareGate.tryComplete(generation)) {
				completePrepare(completion, false);
				return;
			}

			channel->m_streamServer = prepared.streamServer;
			channel->m_streamKey = prepared.streamKey;
			channel->m_title = prepared.title;
			completePrepare(completion, true);
		},
		[weakSelf, generation, completion](const TwitchApiError &) {
			const auto channel = std::dynamic_pointer_cast<TwitchChannel>(weakSelf.lock());
			if (!channel || !channel->m_prepareGate.tryComplete(generation)) {
				completePrepare(completion, false);
				return;
			}
			completePrepare(completion, false);
		});
}

QString TwitchChannel::getStreamProtocol() const
{
	const QString scheme = QUrl(m_streamServer).scheme();
	if (scheme.compare(QStringLiteral("rtmp"), Qt::CaseInsensitive) == 0 || scheme.compare(QStringLiteral("rtmps"), Qt::CaseInsensitive) == 0)
		return scheme.toUpper();
	return {};
}

QString TwitchChannel::getStreamUrl() const
{
	return twitch::configured() ? m_streamServer : QString{};
}

QString TwitchChannel::getStreamKey() const
{
	return twitch::configured() ? m_streamKey : QString{};
}

QString TwitchChannel::getServiceLiveLink() const
{
	return sharedUrl();
}

QString TwitchChannel::getTitle() const
{
	if (auto platform = m_platform.lock())
		return platform->getLiveTitle(m_id);
	return m_title;
}

bool TwitchChannel::isSupportedVideoCodec(const QString &codec) const
{
	return codec.trimmed().compare(QStringLiteral("h264"), Qt::CaseInsensitive) == 0;
}

bool TwitchChannel::isSupportedAudioCodec(const QString &codec) const
{
	return codec.trimmed().compare(QStringLiteral("aac"), Qt::CaseInsensitive) == 0;
}

QJsonObject TwitchChannel::getResumeStreamingParams() const
{
	QJsonObject params;
	params.insert(QStringLiteral("shareUrl"), sharedUrl());
	return params;
}

bool TwitchChannel::setResumeStreamingParams(const QJsonObject &params)
{
	if (!twitch::configured())
		return false;
	const QString shareUrl = params.value(QStringLiteral("shareUrl")).toString();
	if (!shareUrl.isEmpty())
		m_shareUrl = shareUrl;
	return true;
}

void TwitchChannel::updateBasicData(const pls::PlatformChannelData &data)
{
	m_id = data.id;
	m_name = data.name;
	m_login = data.raw.value(QStringLiteral("login")).toString();
	if (m_login.isEmpty())
		m_login = data.raw.value(QStringLiteral("user_login")).toString();
	if (m_name.isEmpty())
		m_name = m_login;
	m_shareUrl = data.raw.value(QStringLiteral("shareUrl")).toString();
	m_title = data.raw.value(QStringLiteral("title")).toString();
}
