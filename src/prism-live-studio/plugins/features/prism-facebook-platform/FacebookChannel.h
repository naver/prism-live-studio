/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef FACEBOOKCHANNEL_H
#define FACEBOOKCHANNEL_H

#include <ILivePlatform.h>
#include "FacebookCommon.h"
#include <QPointer>

class PLSLiveInfo;

namespace pls {

class FacebookPlatform;

class FacebookChannel : public ILiveChannel {
public:
	FacebookChannel(const std::weak_ptr<FacebookPlatform> &platform, const QString &id, const QString &name);
	~FacebookChannel() override = default;

	// ILiveChannel interface
	QString id() const override { return m_channelId; }
	QString name() const override { return m_channelName; }
	ILivePlatformPtr platform() const override;
	PLSLiveInfo *createLiveInfo(QWidget *parent) override;
	bool validateLiveInfo() const override;
	QString sharedUrl() const override;
	void onPrepareLive(std::function<void(bool)> &&callback) override;
	void onLiveEnded() override;
	QString getStreamProtocol() const override
	{
		if (getStreamUrl().startsWith(QStringLiteral("rtmps"), Qt::CaseInsensitive))
			return QStringLiteral("RTMPS");
		return QStringLiteral("RTMP");
	}
	QString getStreamUrl() const override { return getRtmpUrl(); }
	QString getStreamKey() const override { return m_liveInfoData.streamKey; }
	QString getTitle() const override { return m_liveInfoData.title; }
	bool isSupportedVideoCodec(const QString &codec) const override;
	bool isSupportedAudioCodec(const QString &codec) const override;
	QJsonObject getResumeStreamingParams() const override;
	bool setResumeStreamingParams(const QJsonObject &params) override;

	// Basic Data Update
	void updateChannelName(const QString &name) { m_channelName = name; }
	void updateChannelUserId(const QString &profileId) { m_profileId = profileId.trimmed(); }
	QString profileId() const { return m_profileId; }

	// Stream settings for OBS Output Engine
	QString getRtmpUrl() const { return m_liveInfoData.streamUrl; }

	// Live Info Management
	FacebookLiveInfoData &getLiveInfoData() { return m_liveInfoData; }
	const FacebookLiveInfoData &getLiveInfoData() const { return m_liveInfoData; }
	// Preferred mutation path: the callback receives the channel-owned settings by reference.
	void updateSettings(const std::function<void(FacebookLiveInfoData &)> &update);

private:
	void clearLiveData();

	std::weak_ptr<FacebookPlatform> m_platform;
	QString m_channelId;
	QString m_channelName;
	QString m_profileId;
	FacebookLiveInfoData m_liveInfoData;
	QPointer<::PLSLiveInfo> m_liveInfo;
};

} // namespace pls

#endif // FACEBOOKCHANNEL_H
