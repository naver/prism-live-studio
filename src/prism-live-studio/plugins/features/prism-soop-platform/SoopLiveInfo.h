/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <ILivePlatform.h>
#include <PLSLiveInfo.h>

class QLabel;
class QPushButton;

struct SoopDestination {
	QString server;
	QString key;
};

// The current OBS profile owns the destination and its key.
SoopDestination currentSoopDestination();
bool showSoopSettings(QWidget *parent, const pls::ILivePlatformPtr &platform);

class SoopLiveInfo final : public PLSLiveInfo {
public:
	SoopLiveInfo(const pls::ILivePlatformPtr &platform, QWidget *parent);

	QIcon channelIcon(bool isError) const override { return m_platform->channelIcon(isError); }
	void refreshLiveInfo() override;
	bool validateLiveInfo() override;
	bool hasLiveInfoChanges() const override { return false; }
	void saveLiveInfo(bool isPrepareLive) override;
	void cancelPendingLiveInfoRequests() override {}

private:
	pls::ILivePlatformPtr m_platform;
	QLabel *m_status;
	QPushButton *m_settings;
};
