/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef CHANNELCAPSULE_H
#define CHANNELCAPSULE_H

#include <QFrame>
#include <ILivePlatform.h>
#include <memory>

#include "ChannelDashboardState.h"

namespace Ui {
class ChannelCapsule;
}

class ChannelConfigPannel;

class ChannelCapsule : public QFrame {
	Q_OBJECT

public:
	explicit ChannelCapsule(QWidget *parent = nullptr);
	~ChannelCapsule() override;

	void setChannel(const pls::ILiveChannelPtr &channel, bool visible, bool active, bool live, bool liveSessionMember, bool liveEnabled, bool canStopLive, bool loading,
			pls::dashboard::LiveState liveState);
	QString uuid() const;

signals:
	void activeChanged(const QString &uuid, bool active);
	void directionChanged(const QString &uuid, pls::DualOutput direction);
	void disconnectRequested(pls::ILiveChannelPtr channel);
	void showLiveInfoRequested(pls::ILiveChannelPtr channel);
	void shareRequested(pls::ILiveChannelPtr channel);

protected:
	void resizeEvent(QResizeEvent *event) override;

private:
	void updateResponsiveLayout();
	void updateUserName();
	void updateDisplay();
	void updatePlatformBadge();

	std::unique_ptr<Ui::ChannelCapsule> ui;
	ChannelConfigPannel *m_configPanel = nullptr;
	pls::ILiveChannelPtr m_channel;
	bool m_visible = true;
	bool m_active = true;
	bool m_live = false;
	bool m_liveSessionMember = false;
	bool m_liveEnabled = true;
	bool m_canStopLive = false;
	bool m_loading = false;
	pls::dashboard::LiveState m_liveState = pls::dashboard::LiveState::Live;
	bool m_compactLayout = true;
};

#endif // CHANNELCAPSULE_H
