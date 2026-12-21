/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef CUSTOMRTMPPLATFORM_H
#define CUSTOMRTMPPLATFORM_H

#include <ICustomRtmpPlatform.h>
#include <Enums.h>
#include "CustomRtmpData.h"

#include <QHash>
#include <QObject>
#include <QSet>

#include <functional>
#include <memory>

class QWidget;

struct CustomRtmpChannelData {
	enum DataType : int {
		RTMPType = 3,
		SRTType = 4,
		RISTType = 5,
	};

	QString channelUUID;
	bool isUpdated = false;
	QString platformName;
	DataType dataType = RTMPType;
	QString nickName;
	QString channelRtmpUrl;
	bool isTwitchRtmpServerAuto = false;
	QString streamKey;
	QString rtmpUserID;
	QString password;

	bool operator==(const CustomRtmpChannelData &other) const
	{
		return channelUUID == other.channelUUID && isUpdated == other.isUpdated && platformName == other.platformName && dataType == other.dataType && nickName == other.nickName &&
		       channelRtmpUrl == other.channelRtmpUrl && isTwitchRtmpServerAuto == other.isTwitchRtmpServerAuto && streamKey == other.streamKey && rtmpUserID == other.rtmpUserID &&
		       password == other.password;
	}

	bool operator!=(const CustomRtmpChannelData &other) const { return !(*this == other); }
};

class CustomRtmpPlatform : public QObject, public pls::ICustomRtmpPlatform {
	Q_OBJECT
	ENABLE_SHARED_FROM_THIS(CustomRtmpPlatform)

public:
	pls::PlatformId id() const override;
	QString displayName() const override;
	QString channelName(const pls::ILiveChannelPtr &channel) const override;
	QStringList syncName() const override;
	QIcon channelIcon(bool isError = false) const override;
	QString addChannelCardIcon(const QString &platformKey, pls::IOBSThemeAPIPtr theme) const override;
	void login(pls::PlatformLoginSource source, QWidget *parent, std::function<void()> &&onChannelListLoading, std::function<void(pls::PlatformLoginResult)> &&ok,
		   std::function<void(pls::PlatformLoginError)> &&failed) override {};
	void logout() override;
	bool apply(const pls::PlatformState &data) override;
	pls::PlatformState save() const override;
	pls::ILiveChannels getChannels() const override;
	pls::ILiveChannelPtr getChannelById(const QString &channelId) const override;
	void refreshChannels(std::function<void(const pls::ILiveChannels &channels)> &&ok, std::function<void(const pls::PlatformError &error)> &&failed) override;
	void refreshChannels(std::function<void(const pls::ILiveChannels &channels)> &&ok, std::function<void(const pls::PlatformError &error)> &&failed,
			     std::function<void(const pls::PlatformRefreshWarnings &warnings)> &&warnings) override;
	pls::DashboardActivationPolicy dashboardChannelActivePolicy(const pls::ILiveChannelPtr &channel) const override;
	void resetTemporaryDataForChannelRefresh() override;
	void deactivateAppliedData() override;

	void addCustomChannel(const QJsonObject &raw, QWidget *parent, std::function<void()> &&started, std::function<void()> &&ok, std::function<void(pls::PlatformOperationError)> &&failed) override;
	void editCustomChannel(const QString &channelId, QWidget *parent, std::function<void()> &&started, std::function<void()> &&ok,
			       std::function<void(pls::PlatformOperationError)> &&failed) override;
	void removeCustomChannel(const QString &channelId, QWidget *parent, std::function<void()> &&started, std::function<void()> &&ok,
				 std::function<void(pls::PlatformOperationError)> &&failed) override;

	static CustomRtmpChannelData viewDataFromChannel(const pls::PlatformChannelData &channel);
	static bool knownViewFieldsEqual(const CustomRtmpChannelData &left, const CustomRtmpChannelData &right);
	bool isDisplayNameAvailable(const QString &name, const QString &excludedChannelId, QString *errorText) const;
	void setPendingLiveInfoData(const QString &channelId, const CustomRtmpChannelData &data);
	void clearPendingLiveInfoData();
	bool isLiveInfoDisplayNameAvailable(const QString &name, const QString &excludedChannelId, QString *errorText) const;
	void updateCustomChannelData(const QString &channelId, const CustomRtmpChannelData &viewData, std::function<void()> &&started, std::function<void(const CustomRtmpCheckResult &)> &&finished);

private:
	void updateCustomChannelData(const pls::PlatformChannelData &current, const CustomRtmpChannelData &viewData, std::function<void()> &&started,
				     std::function<void(const CustomRtmpCheckResult &)> &&finished);
	bool replaceChannelData(const pls::PlatformChannelData &channel, bool append);

	QList<pls::PlatformChannelData> m_channelData;
	QHash<QString, pls::ILiveChannelPtr> m_channelsById;
	QHash<QString, CustomRtmpChannelData> m_pendingLiveInfoData;
};

#endif // CUSTOMRTMPPLATFORM_H
