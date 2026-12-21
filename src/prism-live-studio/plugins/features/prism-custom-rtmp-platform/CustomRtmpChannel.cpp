/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "CustomRtmpChannel.h"

#include "CustomRtmpPlatform.h"
#include "CustomRtmpServerUtils.h"
#include "PLSRtmpLiveInfo.h"

#include <QUrl>

CustomRtmpChannel::CustomRtmpChannel(std::weak_ptr<CustomRtmpPlatform> platform, pls::PlatformChannelData data) : m_platform(std::move(platform)), m_data(std::move(data))
{
	const QJsonObject customData = m_data.raw.value(QStringLiteral("customData")).toObject();
	m_dataType = static_cast<CustomRtmpChannelData::DataType>(customData.value(QStringLiteral("data_type")).toInt(CustomRtmpChannelData::RTMPType));
}

QString CustomRtmpChannel::id() const
{
	return m_data.id;
}

QString CustomRtmpChannel::name() const
{
	return m_data.name;
}

QString CustomRtmpChannel::channelName() const
{
	return m_data.raw.value(QStringLiteral("customData")).toObject().value(QStringLiteral("channel_name")).toString();
}

pls::ILivePlatformPtr CustomRtmpChannel::platform() const
{
	return m_platform.lock();
}

PLSLiveInfo *CustomRtmpChannel::createLiveInfo(QWidget *parent)
{
	const auto platform = m_platform.lock();
	if (!platform)
		return nullptr;
	return new PLSRtmpLiveInfo(platform, shared_from_this(), CustomRtmpPlatform::viewDataFromChannel(m_data), parent);
}

QString CustomRtmpChannel::sharedUrl() const
{
	return {};
}

void CustomRtmpChannel::onPrepareLive(std::function<void(bool)> &&callback)
{
	if (callback)
		callback(true);
}

QString CustomRtmpChannel::getStreamProtocol() const
{
	switch (m_dataType) {
	case CustomRtmpChannelData::SRTType:
		return QStringLiteral("SRT");
	case CustomRtmpChannelData::RISTType:
		return QStringLiteral("RIST");
	case CustomRtmpChannelData::RTMPType: {
		const auto scheme = QUrl(getStreamUrl()).scheme().toUpper();
		return scheme == QStringLiteral("RTMPS") ? QStringLiteral("RTMPS") : QStringLiteral("RTMP");
	}
	default:
		return QStringLiteral("RTMP");
	}
}

QString CustomRtmpChannel::getStreamUrl() const
{
	const auto customData = m_data.raw.value(QStringLiteral("customData")).toObject();
	const auto streamUrl = customData.value(QStringLiteral("rtmp_url")).toString().trimmed();
	const bool isTwitch = customData.value(QStringLiteral("channel_name")).toString().compare(QStringLiteral("Twitch"), Qt::CaseInsensitive) == 0;
	const bool isAuto = customData.value(QStringLiteral("isTwitchRtmp_ServerAuto")).toBool(false);
	if (!isTwitch) {
		return streamUrl;
	}
	if (!isAuto) {
		return streamUrl;
	}

	QList<QPair<QString, QString>> servers = CustomRtmpServerUtils::initTwitchServer();
	if (!servers.isEmpty() && !servers.first().second.trimmed().isEmpty()) {
		return servers.first().second.trimmed();
	}
	return streamUrl;
}

QString CustomRtmpChannel::getStreamKey() const
{
	return m_data.raw.value(QStringLiteral("customData")).toObject().value(QStringLiteral("stream_key")).toString();
}

QString CustomRtmpChannel::getTitle() const
{
	return {};
}

bool CustomRtmpChannel::isSupportedVideoCodec(const QString &codec) const
{
	Q_UNUSED(codec)
	return true;
}

bool CustomRtmpChannel::isSupportedAudioCodec(const QString &codec) const
{
	Q_UNUSED(codec)
	return true;
}
