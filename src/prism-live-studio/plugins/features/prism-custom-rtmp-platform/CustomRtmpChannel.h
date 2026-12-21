/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef CUSTOMRTMPCHANNEL_H
#define CUSTOMRTMPCHANNEL_H

#include "CustomRtmpPlatform.h"

#include <ILivePlatform.h>

class CustomRtmpChannel : public pls::ILiveChannel {
public:
	CustomRtmpChannel(std::weak_ptr<CustomRtmpPlatform> platform, pls::PlatformChannelData data);

	QString id() const override;
	QString name() const override;
	QString channelName() const;
	pls::ILivePlatformPtr platform() const override;
	PLSLiveInfo *createLiveInfo(QWidget *parent) override;
	QString sharedUrl() const override;

	void onPrepareLive(std::function<void(bool)> &&callback) override;
	QString getStreamProtocol() const override;
	QString getStreamUrl() const override;
	QString getStreamKey() const override;
	QString getTitle() const override;
	CustomRtmpChannelData::DataType dataType() const { return m_dataType; }
	bool isSupportedVideoCodec(const QString &codec) const override;
	bool isSupportedAudioCodec(const QString &codec) const override;

private:
	std::weak_ptr<CustomRtmpPlatform> m_platform;
	pls::PlatformChannelData m_data;
	CustomRtmpChannelData::DataType m_dataType = CustomRtmpChannelData::RTMPType;
};

#endif // CUSTOMRTMPCHANNEL_H
