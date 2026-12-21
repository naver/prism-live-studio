/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLSLIVEINFOFACEBOOK_H
#define PLSLIVEINFOFACEBOOK_H

#include "PLSAPIFacebook.h"
#include "PLSLiveInfo.h"

#include <QList>
#include <QString>
#include <functional>
#include <memory>

namespace Ui {
class PLSLiveInfoFacebook;
}

class QShowEvent;

namespace pls {

class FacebookPlatform;
class FacebookChannel;

enum class FacebookLiveInfoOperation {
	None,
	FetchPublishTargets,
	FetchLiveVideoInfo,
	CheckTimelineLivingPermission,
	CheckPageLivingPermission,
	GetMyPageList,
	UpdateLiveVideo,
};

class PLSLiveInfoFacebook : public PLSLiveInfo {
	Q_OBJECT

public:
	explicit PLSLiveInfoFacebook(const std::shared_ptr<FacebookPlatform> &platform, QWidget *parent = nullptr);
	~PLSLiveInfoFacebook() override;

	QIcon channelIcon(bool isError) const override;
	void refreshLiveInfo() override;
	bool validateLiveInfo() override;
	bool hasLiveInfoChanges() const override;
	void saveLiveInfo(bool isPrepareLive) override;
	void cancelPendingLiveInfoRequests() override {}

	void updateUI();
	void handleFacebookApiError(FacebookLiveInfoOperation operation, const FacebookCommon::RequestError &error);
	void handleFacebookApiSuccess(FacebookLiveInfoOperation operation);

protected:
	void showEvent(QShowEvent *event) override;

private:
	void initComboBoxList();
	void loadChannelState();
	void connectLiveSessionSignals();
	void showSecondaryLoading();
	void hideSecondaryLoading();
	void showPrimarySelectorMenu();
	void showSecondarySelectorMenu();
	void getMyPageListRequestAndCheckPermission(bool showLoading);
	void getMyPageListRequestSuccess(const QList<FacebookPageInfo> &pages);
	void loadInitialLiveInfo();
	void refreshLiveSessionInfo(const FacebookLiveInfoData &requestData);
	FacebookLiveInfoData currentChannelData() const;

	std::shared_ptr<FacebookPlatform> m_platform;
	std::weak_ptr<FacebookChannel> m_channel;
	Ui::PLSLiveInfoFacebook *ui;
	QString m_selectedFirstObjectId;
	QString m_selectedSecondObjectId;
	FacebookLiveInfoData m_lastSavedData;
	quint64 m_refreshGeneration = 0;
	quint64 m_pagePermissionGeneration = 0;
	bool m_initialLoadPending = true;
	FacebookLiveInfoOperation m_lastFailedOperation = FacebookLiveInfoOperation::None;
};

} // namespace pls

#endif // PLSLIVEINFOFACEBOOK_H
