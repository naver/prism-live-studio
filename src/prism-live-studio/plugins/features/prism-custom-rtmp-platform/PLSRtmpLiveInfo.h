/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLSRTMPLIVEINFO_HPP
#define PLSRTMPLIVEINFO_HPP

#include "PLSLiveInfo.h"

#include "CustomRtmpPlatform.h"

#include <memory>

class PLSRtmpChannelView;

namespace Ui {
class PLSRtmpLiveInfo;
}

class PLSRtmpLiveInfo : public PLSLiveInfo {
	Q_OBJECT

public:
	explicit PLSRtmpLiveInfo(std::shared_ptr<CustomRtmpPlatform> platform, pls::ILiveChannelPtr channel, const CustomRtmpChannelData &initialData, QWidget *parent = nullptr);
	~PLSRtmpLiveInfo() override;

	QIcon channelIcon(bool isError) const override;
	void refreshLiveInfo() override;
	bool validateLiveInfo() override;
	bool hasLiveInfoChanges() const override;
	void saveLiveInfo(bool isPrepareLive) override;
	void cancelPendingLiveInfoRequests() override;

protected:
	void showEvent(QShowEvent *event) override;
	PLSRtmpChannelView *channelView() const { return m_channelView; }

private:
	void syncPendingLiveInfoData();

	std::shared_ptr<CustomRtmpPlatform> m_platform;
	pls::ILiveChannelPtr m_channel;
	CustomRtmpChannelData m_initialData;
	PLSRtmpChannelView *m_channelView = nullptr;
	Ui::PLSRtmpLiveInfo *ui = nullptr;
	bool m_saveInProgress = false;
	bool m_retrySave = false;
};

#endif // PLSRTMPLIVEINFO_HPP
