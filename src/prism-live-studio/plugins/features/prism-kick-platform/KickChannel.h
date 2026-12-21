/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <ILivePlatform.h>

class KickPlatform;
class KickChannel final : public pls::ILiveChannel {
public:
	static constexpr int kTitleMaxLength = 140;
	static int titleLength(const QString &title);
	static QString truncateTitle(const QString &title);
	KickChannel(std::weak_ptr<KickPlatform> platform, pls::PlatformChannelData data);
	static bool isUsableCategory(const QString &categoryId, const QString &categoryName);
	pls::IID iid() const override { return pls::IID::LiveChannel; }
	QString id() const override { return m_data.id; }
	QString name() const override { return m_data.name; }
	pls::ILivePlatformPtr platform() const override;
	PLSLiveInfo *createLiveInfo(QWidget *parent) override;
	bool validateLiveInfo() const override;
	QString sharedUrl() const override;
	void onPrepareLive(std::function<void(bool)> &&callback) override;
	void onLiveEnded() override;
	QString getStreamProtocol() const override;
	QString getStreamUrl() const override { return m_streamUrl; }
	QString getStreamKey() const override { return m_streamKey; }
	QString getServiceLiveLink() const override { return sharedUrl(); }
	QString getTitle() const override { return m_title; }
	bool isSupportedVideoCodec(const QString &codec) const override;
	bool isSupportedAudioCodec(const QString &codec) const override;
	QJsonObject getResumeStreamingParams() const override;
	bool setResumeStreamingParams(const QJsonObject &params) override;
	void setTitle(const QString &title);
	QString categoryId() const;
	QString categoryName() const;
	QString categoryThumbnailUrl() const;
	void setLiveInfo(const QString &title, const QString &categoryId, const QString &categoryName, const QString &thumbnailUrl = {});
	void setStream(const QString &url, const QString &key)
	{
		m_streamUrl = url;
		m_streamKey = key;
	}

private:
	std::weak_ptr<KickPlatform> m_platform;
	pls::PlatformChannelData m_data;
	QString m_title;
	QString m_streamUrl;
	QString m_streamKey;
};
