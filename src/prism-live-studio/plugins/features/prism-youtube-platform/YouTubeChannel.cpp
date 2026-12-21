/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "YouTubeChannel.h"
#include "YouTubeConfig.h"
#include "YouTubePlatform.h"
#include "PLSLiveInfoYoutube.h"
#include "PLSYoutubeHelper.h"

#include <IChannelDashboard.h>
#include <obs-frontend-api.h>
#include <InstanceManager.h>
#include <PLSVideoConfig.h>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QUrl>
#include <QVBoxLayout>
#include <liblog.h>
#include <libutils-api.h>
#include <pls-net-url.hpp>

#include <obs-module.h>

namespace {
constexpr auto kModuleName = "YouTubeChannel";
}

YouTubeChannel::YouTubeChannel(std::weak_ptr<YouTubePlatform> platform, const QString &id, const QString &name) : m_platform(std::move(platform)), m_id(id), m_name(name) {}

QString YouTubeChannel::id() const
{
	return m_id;
}

QString YouTubeChannel::name() const
{
	return m_name;
}

pls::ILivePlatformPtr YouTubeChannel::platform() const
{
	return m_platform.lock();
}

QString YouTubeChannel::sharedUrl() const
{
	const auto platform = m_platform.lock();
	if (platform) {
		const auto &data = platform->getSelectData();
		const bool isLiving = obs_frontend_streaming_active();
		if (!data._id.isEmpty() && (!data.isNormalLive || isLiving)) {
			return pls::platform_url::expanded(g_plsYoutubeShareUrl, data._id);
		}
	}
	return pls::platform_url::configured(g_youtubeUrl + QStringLiteral("/channel/") + QString::fromUtf8(QUrl::toPercentEncoding(m_id)));
}

bool YouTubeChannel::supportsRehearsal(bool *rehearsalOnly) const
{
	if (rehearsalOnly)
		*rehearsalOnly = false;
	return true;
}

void YouTubeChannel::updateBasicData(const QString &name)
{
	m_name = name;
}

PLSLiveInfo *YouTubeChannel::createLiveInfo(QWidget *parent)
{
	return new PLSLiveInfoYoutube(m_platform.lock(), parent);
}

bool YouTubeChannel::checkLiveInfoOperation(QWidget *parent)
{
	const auto platform = m_platform.lock();
	return platform && platform->checkLiveInfoOperation(parent);
}

bool YouTubeChannel::validateLiveInfo() const
{
	const auto platform = m_platform.lock();
	if (!platform)
		return false;

	const auto &data = platform->getSelectData();
	if (data.title.trimmed().isEmpty()) {
		platform->createNewNormalData();
		platform->setSelectData(platform->getNormalLiveData());
	}

	const auto &newData = platform->getSelectData();
	return !newData.title.trimmed().isEmpty() && !newData.categoryID.isEmpty() && !newData.privacyStatus.isEmpty();
}

void YouTubeChannel::onPrepareLive(std::function<void(bool)> &&callback)
{
	const auto platform = m_platform.lock();
	if (!platform) {
		if (callback)
			callback(false);
		return;
	}
	platform->prepareLive(std::move(callback), QCoreApplication::instance());
}

void YouTubeChannel::onLiveStarted(bool success, bool recovery)
{
	auto platform = m_platform.lock();
	if (!platform)
		return;
	if (success)
		platform->onYoutubeLiveStarted();
	else
		platform->onYoutubeLiveStartFailed(recovery);
}

void YouTubeChannel::onLiveEnded()
{
	auto platform = m_platform.lock();
	if (platform)
		platform->onYoutubeLiveStoped();
}

QString YouTubeChannel::getStreamProtocol() const
{
	const QString streamUrl = getStreamUrl();
	if (streamUrl.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive) || streamUrl.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive))
		return QStringLiteral("HLS");
	if (streamUrl.startsWith(QStringLiteral("rtmps://"), Qt::CaseInsensitive))
		return QStringLiteral("RTMPS");
	if (streamUrl.startsWith(QStringLiteral("rtmp://"), Qt::CaseInsensitive))
		return QStringLiteral("RTMP");
	return {};
}

QString YouTubeChannel::getStreamUrl() const
{
	const auto platform = m_platform.lock();
	return youtube::configured() && platform ? platform->getSelectData().streamUrl : QString{};
}

QString YouTubeChannel::getStreamKey() const
{
	const auto platform = m_platform.lock();
	return youtube::configured() && platform ? platform->getSelectData().streamKey : QString{};
}

QString YouTubeChannel::getServiceLiveLink() const
{
	return sharedUrl();
}

QJsonObject YouTubeChannel::getResumeStreamingParams() const
{
	const auto platform = m_platform.lock();
	return platform ? platform->getResumeStreamingParams() : QJsonObject{};
}

bool YouTubeChannel::setResumeStreamingParams(const QJsonObject &params)
{
	const auto platform = m_platform.lock();
	return youtube::configured() && platform && platform->setResumeStreamingParams(params);
}

QString YouTubeChannel::getTitle() const
{
	const auto platform = m_platform.lock();
	return platform ? platform->getSelectData().title : QString{};
}

bool YouTubeChannel::isSupportedVideoCodec(const QString &codec) const
{
	const auto platform = m_platform.lock();
	const QString normalizedCodec = codec.trimmed().toLower();
	if (platform && platform->getSettingIngestionType() == PLSYoutubeLiveinfoData::IngestionType::Hls)
		return normalizedCodec == QStringLiteral("h264") || normalizedCodec == QStringLiteral("hevc");
	return normalizedCodec == QStringLiteral("h264") || normalizedCodec == QStringLiteral("hevc") || normalizedCodec == QStringLiteral("av1");
}

bool YouTubeChannel::isSupportedAudioCodec(const QString &codec) const
{
	return codec.trimmed().compare(QStringLiteral("aac"), Qt::CaseInsensitive) == 0;
}

QList<pls::ChannelMenuAction> YouTubeChannel::extraMenuActions() const
{
	const auto platform = m_platform.lock();
	const QString videoId = platform ? platform->getSelectData()._id : QString{};
	const QString url = videoId.isEmpty() ? pls::platform_url::expanded(g_plsYoutubeStudioChannelUrl, m_id) : pls::platform_url::expanded(g_plsYoutubeStudioManagerUrl, videoId);
	if (url.isEmpty())
		return {};
	const QString menuText = trText("Youtube.Menu.GoToYoutubeControl");
	return {{menuText, [url]() { QDesktopServices::openUrl(QUrl(url)); }}};
}
