/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PRISM_TWITCH_CHANNEL_H
#define PRISM_TWITCH_CHANNEL_H

#include <memory>

#include <ILivePlatform.h>

#include "TwitchPrepareLiveUtils.h"

class TwitchPlatform;

class TwitchChannel final : public pls::ILiveChannel {
public:
	TwitchChannel(std::weak_ptr<TwitchPlatform> platform, const pls::PlatformChannelData &data);
	~TwitchChannel() override = default;

	pls::IID iid() const override;
	QString id() const override;
	QString name() const override;
	pls::ILivePlatformPtr platform() const override;

	PLSLiveInfo *createLiveInfo(QWidget *parent) override;
	bool validateLiveInfo() const override;
	QString sharedUrl() const override;
	QList<pls::ChannelMenuAction> extraMenuActions() const override;

	void onPrepareLive(std::function<void(bool)> &&callback) override;
	QString getStreamProtocol() const override;
	QString getStreamUrl() const override;
	QString getStreamKey() const override;
	QString getServiceLiveLink() const override;
	QString getTitle() const override;

	bool isSupportedVideoCodec(const QString &codec) const override;
	bool isSupportedAudioCodec(const QString &codec) const override;

	QJsonObject getResumeStreamingParams() const override;
	bool setResumeStreamingParams(const QJsonObject &params) override;

	void updateBasicData(const pls::PlatformChannelData &data);
	QString login() const { return m_login; }

private:
	std::weak_ptr<TwitchPlatform> m_platform;
	QString m_id;
	QString m_name;
	QString m_login;
	QString m_shareUrl;
	QString m_title;
	QString m_streamServer;
	QString m_streamKey;
	twitch_prepare_live::GenerationGate m_prepareGate;
};

#endif // PRISM_TWITCH_CHANNEL_H
