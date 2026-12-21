/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef CHANNELCONFIGPANNEL_H
#define CHANNELCONFIGPANNEL_H

#include <QFrame>
#include <ILivePlatform.h>
#include <memory>

namespace Ui {
class ChannelConfigPannel;
}

class QMenu;

class ChannelConfigPannel : public QFrame {
	Q_OBJECT

public:
	explicit ChannelConfigPannel(QWidget *parent = nullptr);
	~ChannelConfigPannel() override;

	void setChannel(const pls::ILiveChannelPtr &channel, bool active, bool live, bool liveEnabled, bool canStopLive, bool loading);
	void setCompactLayout(bool compact);

signals:
	void activeChanged(const QString &uuid, bool active);
	void directionChanged(const QString &uuid, pls::DualOutput direction);
	void disconnectRequested(pls::ILiveChannelPtr channel);
	void showLiveInfoRequested(pls::ILiveChannelPtr channel);
	void shareRequested(pls::ILiveChannelPtr channel);
	void controlLayoutChanged();

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	void showMenu();
	void updateEnableSwitchToolTip();
	void showDualOutputMenu();
	void cancelDualOutputMenu();
	void updateDualOutputUi();
	void updateDualOutputUi(pls::DualOutput direction);

	std::unique_ptr<Ui::ChannelConfigPannel> ui;
	pls::ILiveChannelPtr m_channel;
	bool m_active = false;
	bool m_live = false;
	bool m_loading = false;
	bool m_bDualoutputMenuShow = false;
	bool m_compactLayout = false;
	std::unique_ptr<QMenu> m_dualMenu;
};

#endif // CHANNELCONFIGPANNEL_H
