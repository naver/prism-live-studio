/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PRISM_BAND_CHANNEL_H
#define PRISM_BAND_CHANNEL_H

#include <memory>

#include <ILivePlatform.h>

class BandPlatform;

class BandChannel final : public pls::ILiveChannel {
public:
	BandChannel(std::weak_ptr<BandPlatform> platform, const pls::PlatformChannelData &data);
	~BandChannel() override = default;

	pls::IID iid() const override;
	QString id() const override;
	QString name() const override;
	pls::ILivePlatformPtr platform() const override;

	PLSLiveInfo *createLiveInfo(QWidget *) override { return nullptr; }
	bool validateLiveInfo() const override { return false; }
	QString errorString() const override;
	QList<pls::ChannelMenuAction> extraMenuActions() const override;

	QString sharedUrl() const override { return m_shareUrl; }
	void onPrepareLive(std::function<void(bool)> &&callback) override;
	QString getStreamProtocol() const override { return {}; }
	QString getStreamUrl() const override { return {}; }
	QString getStreamKey() const override { return {}; }
	QString getTitle() const override { return {}; }
	bool isSupportedVideoCodec(const QString &) const override { return false; }
	bool isSupportedAudioCodec(const QString &) const override { return false; }
	bool setResumeStreamingParams(const QJsonObject &) override { return false; }

private:
	std::weak_ptr<BandPlatform> m_platform;
	QString m_id;
	QString m_name;
	QString m_shareUrl;
};

#endif // PRISM_BAND_CHANNEL_H
