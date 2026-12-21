/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef YOUTUBECHANNEL_H
#define YOUTUBECHANNEL_H

#include <memory>

#include <ILivePlatform.h>
#include <QList>
#include <QObject>

class YouTubePlatform;

class YouTubeChannel : public pls::ILiveChannel {
public:
	YouTubeChannel(std::weak_ptr<YouTubePlatform> platform, const QString &id, const QString &name);

	QString id() const override;
	QString name() const override;
	pls::ILivePlatformPtr platform() const override;

	QString sharedUrl() const override;
	bool supportsRehearsal(bool *rehearsalOnly = nullptr) const override;
	PLSLiveInfo *createLiveInfo(QWidget *parent) override;
	bool checkLiveInfoOperation(QWidget *parent) override;
	bool validateLiveInfo() const override;

	QList<pls::ChannelMenuAction> extraMenuActions() const override;

	void onPrepareLive(std::function<void(bool)> &&callback) override;
	void onLiveStarted(bool success, bool recovery = false) override;
	void onLiveEnded() override;
	QString getStreamProtocol() const override;
	QString getStreamUrl() const override;
	QString getStreamKey() const override;
	QString getServiceLiveLink() const override;
	QJsonObject getResumeStreamingParams() const override;
	bool setResumeStreamingParams(const QJsonObject &params) override;
	QString getTitle() const override;
	bool isSupportedVideoCodec(const QString &codec) const override;
	bool isSupportedAudioCodec(const QString &codec) const override;

	void updateBasicData(const QString &name);

private:
	std::weak_ptr<YouTubePlatform> m_platform; // weak_ptr avoids cycle with Platform::m_channels
	QString m_id;
	QString m_name;
};

#endif // YOUTUBECHANNEL_H
