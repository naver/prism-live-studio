/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef CHANNELDASHBOARDVIEW_H
#define CHANNELDASHBOARDVIEW_H

#include <functional>

#include <QFrame>
#include <QHash>
#include <QPointer>
#include <QQueue>

#include <IChannelDashboard.h>
#include <ILivePlatform.h>

#include "ChannelDashboardState.h"

class PLSChannelsArea;
class ChannelDashboard;

struct ChannelEntry {
	pls::PlatformId platformId;
	QString channelId;
	QString channelName;
	QString platformOrderKey;
	bool visible = true;
	bool active = false;
	bool liveSessionMember = false;
	bool liveEnabled = true;
	pls::dashboard::LiveState liveState = pls::dashboard::LiveState::Live;
	pls::DualOutput direction = pls::DualOutput::Horizontal;

	QString uuid() const { return pls_platform_id_name(platformId) + QLatin1Char('-') + channelId; }
};

class ChannelDashboardView final : public QFrame {
	Q_OBJECT

public:
	explicit ChannelDashboardView(ChannelDashboard &owner, QWidget *parent = nullptr);
	~ChannelDashboardView() override;

	void refreshSessionPhase();

	void initializeDashboard(const pls::ILivePlatforms &platforms, const pls::IChannelDashboard::UiData &uiData);
	void refreshDirectionStates(const pls::IChannelDashboard::UiData &uiData);
	void updateChannelUI(const pls::ILiveChannelPtr &channel);
	void setLiveChannels(const pls::ILiveChannels &channels);
	void clearLiveChannels();
	void setLiveChannelEnabled(const pls::ILiveChannelPtr &channel, bool enabled);
	void setLiveChannelState(const QString &uuid, pls::dashboard::LiveState state);
	pls::IChannelDashboard::UiData updatePlatformChannels(const pls::ILivePlatformPtr &platform, const pls::IChannelDashboard::UiData &currentUiData, pls::IChannelDashboard::UpdateReason reason);
	void clearDashboardRuntime();
	void showGlobalLoading(bool visible);
	pls::ILiveChannels channelsInDisplayOrder(const pls::ILiveChannels &channels) const;
	pls::ILivePlatformPtr availablePlatform(pls::PlatformId id) const;
	void loginDashboardPlatform(pls::PlatformId platformId, std::function<void(bool)> callback = {});

private:
	struct ActiveChange {
		QString uuid;
		bool active = false;
	};
	struct ExpiredAction {
		pls::PlatformId platformId;
		bool toAsk = true;
		quint64 generation = 0;
	};

	void buildUi();
	void rebuildEntries();
	void refreshArea();
	void refreshLiveSessionArea();
	pls::ILiveChannels orderedChannels() const;
	ChannelEntry *findEntry(const QString &uuid);
	const ChannelEntry *findEntry(const QString &uuid) const;
	pls::ILivePlatformPtr platform(pls::PlatformId id) const;

	QString entryPlatformOrderKey(const pls::ILivePlatformPtr &platform, const pls::ILiveChannelPtr &channel) const;
	void refreshEntryPlatformOrderKeys();
	int platformOrderIndex(const QString &platformOrderKey);
	void sortChannelEntries();

	void handleDisconnectRequested(const pls::ILiveChannelPtr &channel);
	void handleActiveChanged(const QString &uuid, bool requestedActive);
	void handleDirectionChanged(const QString &uuid, pls::DualOutput direction);
	bool showLimitedAlert(ChannelEntry *entry, const pls::DashboardActivationPolicy &policy, bool requestedActive, pls::DualOutput direction);
	void restoreActiveSwitch(const ChannelEntry &entry);
	void restoreLiveSwitch(const ChannelEntry &entry);
	void syncActiveState(const pls::IChannelDashboard::UiData &uiData);
	void commitActiveChanges(const QList<ActiveChange> &changes, pls::SaveMode mode);
	void applyActiveLimit();

	pls::DashboardActivationPolicy activePolicy(const ChannelEntry &entry) const;
	QList<ChannelEntry *> activeEntriesForPlatform(pls::PlatformId platformId, const QString &exceptChannelId = {});
	ChannelEntry *firstActiveExclusiveEntry();
	int activeChannelCount() const;
	int liveEnabledChannelCount() const;
	int maxActiveDashboardChannels() const;
	void setEntryActive(ChannelEntry &entry, bool active);
	bool confirmAlert(const QString &message, const QString &title = QString());
	void showAlert(const QString &messageKey);

	ChannelDashboard &m_owner;
	PLSChannelsArea *m_channelsArea = nullptr;
	pls::ILivePlatforms m_platforms;
	pls::ILivePlatforms m_availablePlatforms;
	pls::IChannelDashboard::UiData m_uiData;
	QHash<QString, ChannelEntry> m_entriesByUuid;
	QList<QString> m_orderedUuids;
	QHash<QString, int> m_orderIndex;
	bool m_isLive = false;
};

#endif // CHANNELDASHBOARDVIEW_H
