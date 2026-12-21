/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "FacebookChannel.h"
#include "FacebookPlatform.h"
#include "PLSLiveInfoFacebook.h"
#include <FrontendStreamingState.h>
#include <IChannelDashboard.h>
#include <InstanceManager.h>
#include <EventBus.h>
#include <liblog.h>
#include <libprism.h>
#include <QApplication>
#include <QDialogButtonBox>
#include <obs-module.h>
#include "PLSVideoConfig.h"

namespace pls {

static constexpr auto MODULE_PlatformService = "PlatformService";

namespace {
constexpr int FACEBOOK_RESUME_SCHEMA_VERSION = 1;
#define FACEBOOK_RESUME_SCHEMA_VERSION_KEY QStringLiteral("schemaVersion")
#define FACEBOOK_RESUME_LIVE_ID_KEY QStringLiteral("liveId")
#define FACEBOOK_RESUME_VIDEO_ID_KEY QStringLiteral("videoId")
#define FACEBOOK_RESUME_SHARE_LINK_KEY QStringLiteral("shareLink")
#define FACEBOOK_RESUME_TITLE_KEY QStringLiteral("title")
#define FACEBOOK_RESUME_DESCRIPTION_KEY QStringLiteral("description")
#define FACEBOOK_RESUME_FIRST_OBJECT_ID_KEY QStringLiteral("firstObjectId")
#define FACEBOOK_RESUME_FIRST_OBJECT_NAME_KEY QStringLiteral("firstObjectName")
#define FACEBOOK_RESUME_SECOND_OBJECT_NAME_KEY QStringLiteral("secondObjectName")
#define FACEBOOK_RESUME_SECOND_OBJECT_ID_KEY QStringLiteral("secondObjectId")
#define FACEBOOK_RESUME_STREAM_URL_KEY QStringLiteral("streamUrl")
#define FACEBOOK_RESUME_STREAM_KEY_KEY QStringLiteral("streamKey")
#define FACEBOOK_RESUME_PAGE_ACCESS_TOKEN_KEY QStringLiteral("pageAccessToken")

QString facebookChannelTr(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

bool readString(const QJsonObject &object, const QString &key, QString &value)
{
	const QJsonValue jsonValue = object.value(key);
	if (!jsonValue.isString())
		return false;

	value = jsonValue.toString();
	return true;
}

bool isSupportedPrivacy(const QString &privacyStatus)
{
	const QString normalized = privacyStatus.trimmed().toUpper();
	return normalized == QString::fromUtf8(TimelinePublicId).toUpper() || normalized == QString::fromUtf8(TimelineFriendsId).toUpper() || normalized == QString::fromUtf8(TimelineSelfId).toUpper();
}

} // namespace

FacebookChannel::FacebookChannel(const std::weak_ptr<FacebookPlatform> &platform, const QString &id, const QString &name) : m_platform(platform), m_channelId(id)
{
	m_channelName = name;
}

ILivePlatformPtr FacebookChannel::platform() const
{
	return m_platform.lock();
}

PLSLiveInfo *FacebookChannel::createLiveInfo(QWidget *parent)
{
	m_liveInfo = new PLSLiveInfoFacebook(m_platform.lock(), parent);
	return m_liveInfo;
}

bool FacebookChannel::validateLiveInfo() const
{
	if (m_platform.expired())
		return false;

	if (m_liveInfoData.isTimeline())
		return isSupportedPrivacy(m_liveInfoData.secondObjectId);

	return m_liveInfoData.isPage() && !m_liveInfoData.secondObjectId.trimmed().isEmpty() && m_liveInfoData.secondObjectName != PAGE_COMBOX_DEFAULT_TEXT;
}

QString FacebookChannel::sharedUrl() const
{
	// Facebook only exposes a shareable live-video URL after the broadcast has
	// started. Do not fall back to the profile/page URL here: that would make
	// the channel Share button available before the live session begins.
	if (!FacebookCommon::isLiving())
		return {};

	if (!m_liveInfoData.shareLink.trimmed().isEmpty())
		return m_liveInfoData.shareLink.trimmed();
	return {};
}

bool FacebookChannel::isSupportedVideoCodec(const QString &codec) const
{
	return codec.trimmed().compare(QStringLiteral("h264"), Qt::CaseInsensitive) == 0;
}

bool FacebookChannel::isSupportedAudioCodec(const QString &codec) const
{
	return codec.trimmed().compare(QStringLiteral("aac"), Qt::CaseInsensitive) == 0;
}

void FacebookChannel::updateSettings(const std::function<void(FacebookLiveInfoData &)> &update)
{
	if (!update)
		return;

	update(m_liveInfoData);
}

void FacebookChannel::clearLiveData()
{
	FacebookLiveInfoData liveInfoData;
	updateSettings([&liveInfoData](auto &data) { data = liveInfoData; });

	if (auto *liveInfo = qobject_cast<PLSLiveInfoFacebook *>(m_liveInfo.data()))
		liveInfo->updateUI();
}

QJsonObject FacebookChannel::getResumeStreamingParams() const
{
	QJsonObject params{
		{FACEBOOK_RESUME_SCHEMA_VERSION_KEY, FACEBOOK_RESUME_SCHEMA_VERSION},
		{FACEBOOK_RESUME_LIVE_ID_KEY, m_liveInfoData.liveId},
		{FACEBOOK_RESUME_VIDEO_ID_KEY, m_liveInfoData.videoId},
		{FACEBOOK_RESUME_SHARE_LINK_KEY, m_liveInfoData.shareLink},
		{FACEBOOK_RESUME_TITLE_KEY, m_liveInfoData.title},
		{FACEBOOK_RESUME_DESCRIPTION_KEY, m_liveInfoData.description},
		{FACEBOOK_RESUME_FIRST_OBJECT_ID_KEY, m_liveInfoData.firstObjectId},
		{FACEBOOK_RESUME_FIRST_OBJECT_NAME_KEY, m_liveInfoData.getFirstObjectName()},
		{FACEBOOK_RESUME_SECOND_OBJECT_NAME_KEY, m_liveInfoData.secondObjectName},
		{FACEBOOK_RESUME_SECOND_OBJECT_ID_KEY, m_liveInfoData.secondObjectId},
		{FACEBOOK_RESUME_STREAM_URL_KEY, m_liveInfoData.streamUrl},
		{FACEBOOK_RESUME_STREAM_KEY_KEY, m_liveInfoData.streamKey},
	};
	if (m_liveInfoData.isPage()) {
		if (const auto platform = m_platform.lock())
			params.insert(FACEBOOK_RESUME_PAGE_ACCESS_TOKEN_KEY, platform->pageAccessToken(m_liveInfoData.secondObjectId));
	}
	return params;
}

bool FacebookChannel::setResumeStreamingParams(const QJsonObject &params)
{
	const auto platform = m_platform.lock();
	if (!platform || params.value(FACEBOOK_RESUME_SCHEMA_VERSION_KEY).toInt(-1) != FACEBOOK_RESUME_SCHEMA_VERSION)
		return false;

	FacebookLiveInfoData restoredData = m_liveInfoData;
	if (!readString(params, FACEBOOK_RESUME_TITLE_KEY, restoredData.title))
		return false;
	if (!readString(params, FACEBOOK_RESUME_DESCRIPTION_KEY, restoredData.description))
		return false;
	if (!readString(params, FACEBOOK_RESUME_STREAM_URL_KEY, restoredData.streamUrl))
		return false;
	if (!readString(params, FACEBOOK_RESUME_STREAM_KEY_KEY, restoredData.streamKey))
		return false;
	if (!readString(params, FACEBOOK_RESUME_FIRST_OBJECT_ID_KEY, restoredData.firstObjectId))
		return false;
	if (!readString(params, FACEBOOK_RESUME_SECOND_OBJECT_NAME_KEY, restoredData.secondObjectName))
		return false;
	if (!readString(params, FACEBOOK_RESUME_SHARE_LINK_KEY, restoredData.shareLink)) {
		return false;
	}

	readString(params, FACEBOOK_RESUME_VIDEO_ID_KEY, restoredData.videoId);
	readString(params, FACEBOOK_RESUME_LIVE_ID_KEY, restoredData.liveId);

	restoredData.firstObjectName = restoredData.getFirstObjectName();
	if (!readString(params, FACEBOOK_RESUME_SECOND_OBJECT_ID_KEY, restoredData.secondObjectId))
		return false;

	if (restoredData.isTimeline())
		restoredData.secondObjectName = restoredData.getTimelineSecondObjectName();
	if (restoredData.isPage()) {
		QString pageAccessToken = platform->pageAccessToken(restoredData.secondObjectId);
		if (params.contains(FACEBOOK_RESUME_PAGE_ACCESS_TOKEN_KEY) && !readString(params, FACEBOOK_RESUME_PAGE_ACCESS_TOKEN_KEY, pageAccessToken))
			return false;
		if (pageAccessToken.isEmpty()) {
			PLS_WARN(MODULE_PlatformService, "Cannot restore Facebook Page live: Page access token is missing");
			return false;
		}
		platform->setPageTargets({FacebookPageInfo(
			{{QStringLiteral("id"), restoredData.secondObjectId}, {QStringLiteral("name"), restoredData.secondObjectName}, {QStringLiteral("access_token"), pageAccessToken}})});
	}

	updateSettings([restoredData = std::move(restoredData)](auto &liveInfoData) mutable { liveInfoData = std::move(restoredData); });
	return true;
}

void FacebookChannel::onPrepareLive(std::function<void(bool)> &&callback)
{
	const auto platform = m_platform.lock();
	if (!platform) {
		PLS_ERROR(MODULE_PlatformService, "FacebookChannel::onPrepareLive failed: platform pointer is null");
		if (callback)
			callback(false);
		return;
	}

	if (!validateLiveInfo()) {
		PLS_ERROR(MODULE_PlatformService, "FacebookChannel::onPrepareLive failed: live info is invalid");
		if (callback)
			callback(false);
		return;
	}

	platform->createLiveVideo(std::dynamic_pointer_cast<FacebookChannel>(shared_from_this()), std::move(callback));
}

void FacebookChannel::onLiveEnded()
{
	// End the Facebook broadcast before clearing the IDs retained by the channel.
	if (const auto platform = m_platform.lock())
		platform->onLiveEnded();

	// Match the reference Facebook platform: the end-live callback clears the
	// complete per-broadcast state, not only the editable title/description.
	clearLiveData();
}

} // namespace pls
