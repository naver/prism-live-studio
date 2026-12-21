/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLSCHANNELSAREA_H
#define PLSCHANNELSAREA_H

#include <memory>

#include <QFrame>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QPointer>
#include <QSet>

#include <IChannelDashboard.h>
#include <ILivePlatform.h>

#include "ChannelDashboardState.h"

namespace Ui {
class ChannelsArea;
}

class ChannelCapsule;
class ChannelsEmptyStatePanel;
class ChannelsLoadingOverlay;
class PLSChannelShareDialog;
class QAction;
class QMenu;
class QPushButton;

class PLSChannelsArea : public QFrame {
	Q_OBJECT

public:
	struct ChannelState {
		QString uuid;
		bool visible = true;
		bool active = false;
		bool liveSessionMember = false;
		bool liveEnabled = true;
		pls::dashboard::LiveState liveState = pls::dashboard::LiveState::Live;
	};
	using ChannelStates = QList<ChannelState>;

	explicit PLSChannelsArea(QWidget *parent = nullptr);
	~PLSChannelsArea() override;

	void setPlatforms(const pls::ILivePlatforms &platforms);
	void setChannels(const pls::ILiveChannels &channels, const ChannelStates &states, bool live);
	void updateChannelStates(const ChannelStates &states);
	void updateChannelUI(const pls::ILiveChannelPtr &channel);
	void setChannelState(const QString &uuid, bool visible, bool active);
	void setLiveChannelAvailability(const QString &uuid, bool sessionMember, bool enabled);
	void setLiveChannelState(const QString &uuid, pls::dashboard::LiveState state);
	void setLoading(bool loading);
	void setInteractionBlocked(bool blocked);
	void setLiveState(bool live);
	void refreshSessionPhase();
	void closeChannelPopups();
	void clearRuntime();

signals:
	void loginRequested(pls::ILivePlatformPtr platform);
	void activeChanged(const QString &uuid, bool active);
	void directionChanged(const QString &uuid, pls::DualOutput direction);
	void disconnectRequested(pls::ILiveChannelPtr channel);
	void showLiveInfoRequested(pls::ILiveChannelPtr channel);
	void customRtmpRequested(QJsonObject raw);

protected:
	void showEvent(QShowEvent *event) override;

private:
	void createHeader();
	void showAddDialog();
	void showAddChannelMenu();
	void showShareDialog(const pls::ILiveChannelPtr &channel);
	void updateInteractionEnabled();
	void updateLoadingOverlayVisibility();
	void applyChannelState(const ChannelState &state);
	int liveEnabledChannelCount() const;
	void refreshAllCapsules();
	void refreshCapsules(const QSet<QString> &uuids);
	void updateCapsule(ChannelCapsule *capsule, const pls::ILiveChannelPtr &channel, int liveEnabledCount);

	std::unique_ptr<Ui::ChannelsArea> ui;
	ChannelsLoadingOverlay *m_loadingOverlay = nullptr;
	QPushButton *m_addChannelButton = nullptr;
	ChannelsEmptyStatePanel *m_emptyPanel = nullptr;
	pls::ILivePlatforms m_platforms;
	pls::ILiveChannels m_channels;
	QHash<QString, ChannelCapsule *> m_capsules;
	QHash<QString, bool> m_visibleStates;
	QHash<QString, bool> m_activeStates;
	QHash<QString, bool> m_liveSessionMembers;
	QHash<QString, bool> m_liveEnabledStates;
	QHash<QString, pls::dashboard::LiveState> m_liveStates;
	QPointer<QMenu> m_addChannelMenu;
	QPointer<PLSChannelShareDialog> m_shareDialog;
	bool m_loading = false;
	bool m_interactionBlocked = false;
	bool m_live = false;
	bool m_firstLoadPending = true;
};

#endif // PLSCHANNELSAREA_H
