/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLSLIVEINFOYOUTUBE_H
#define PLSLIVEINFOYOUTUBE_H

#include <memory>
#include <vector>

#include <QMap>

#include "PLSLiveInfo.h"
#include <PLSScheduleCombox.h>
#include "YouTubePlatform.h"

class QLabel;
class QResizeEvent;
class QTimer;

namespace Ui {
class PLSLiveInfoYoutube;
}

class PLSLiveInfoYoutube : public PLSLiveInfo {
	Q_OBJECT
public:
	explicit PLSLiveInfoYoutube(std::shared_ptr<YouTubePlatform> platform, QWidget *parent = nullptr);
	~PLSLiveInfoYoutube() override;

	QIcon channelIcon(bool isError) const override;
	void refreshLiveInfo() override;
	bool validateLiveInfo() override;
	bool hasLiveInfoChanges() const override;
	void saveLiveInfo(bool isPrepareLive) override;
	void cancelPendingLiveInfoRequests() override;

protected:
	void showEvent(QShowEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;

private:
	enum class LiveInfoErrorSource {
		PlatformStatus,
		ApiOperation,
		StartCondition,
		RequiredField,
		FieldFormat,
		Image,
	};

	enum class RetryOperation {
		None, // Errors without a retry action, including a failed schedule switch.
		RefreshCategoryList,
		RefreshCurrentBroadcast,
		RefreshScheduleList,
		SaveLiveInfo,
	};

	struct RequiredFieldValidation {
		bool valid{false};
		QString errorMessage;
	};

	Ui::PLSLiveInfoYoutube *ui;
	std::shared_ptr<YouTubePlatform> m_platform;

	void initUI();
	void setupFirstUI();
	void setupResolutionButton();
	void setupLatencyHelpIcon();
	void showWarning(const QString &message);
	std::vector<PLSScheComboxItemData> m_vecItemDatas;

	void refreshUI();

	void refreshPrivacy();
	void refreshLatency();

	RequiredFieldValidation validateRequiredFields() const;
	bool isFormValid() const;
	PLSYoutubeLiveinfoData buildUIDataFromForm() const;

	QString m_enteredID;
	bool m_isSavingLiveInfo{false};
	bool m_initialized{false};
	bool m_isSwitchingSchedule{false};
	// Bumped by cancelPendingLiveInfoRequests(); async callbacks captured before a bump ignore their
	// result if the generation has since changed, since m_platform's underlying requests don't
	// support genuine mid-flight cancellation. Refresh and save get separate counters so a refresh
	// triggered while a save is in flight (or vice versa) can't silently strand the other's cleanup
	// (e.g. leaving m_isSavingLiveInfo stuck true).
	int m_refreshGeneration{0};
	int m_saveGeneration{0};
	int m_thumbnailGeneration{0};
	bool m_thumbnailChanged{false};
	QMap<LiveInfoErrorSource, QString> m_liveInfoErrors;
	QMap<RetryOperation, YoutubeErrorHandle::InfoResult> m_operationErrors;
	RetryOperation m_retryOperation{RetryOperation::None};
	QString m_titleFormatError;
	QString m_descriptionFormatError;
	QString m_lastNotifiedError;
	bool m_hasNotifiedStatus{false};
	bool m_forceRetryNotification{false};

	void saveTempNormalDataWhenSwitch() const;
	void refreshAllLiveInfo(bool forceNotify);
	void retryScheduleList();
	void loadScheduleSelection(const QString &selectID);
	void setLiveInfoError(LiveInfoErrorSource source, const QString &errorMessage, RetryOperation retryOperation = RetryOperation::None, bool forceNotify = false);
	void clearLiveInfoError(LiveInfoErrorSource source, bool forceNotify = false);
	QString currentErrorMessage() const;
	void notifyLiveInfoState(bool forceNotify = false);
	void updateFormErrors();
	QString platformErrorMessage(const YoutubeErrorHandle::InfoResult &result, const QString &fallbackKey) const;
	void clearApiOperationError(RetryOperation retryOperation);
	void syncApiOperationError();
	void finishApiOperation(const YoutubeErrorHandle::InfoResult &result, RetryOperation retryOperation, const QString &fallbackKey, bool forceNotify = false);

private slots:
	void scheduleButtonClicked();
	void scheduleItemClick(const QString selectID);
	void reloadScheduleList();

	void titleEdited();
	void descriptionEdited();

	void refreshTitleDescri();
	void refreshCategory();
	void refreshSchedulePopButton();
	void doUpdateOkState();

	void refreshRadios();
	void setKidsRadioButtonClick(bool checked = false);
	void setNotKidsRadioButtonClick(bool checked = false);
	void refreshUltraTipLabelVisible();

	void refreshThumbnailButton();
	void onImageSelected(const QString &imageFilePath);
	void onImageErrorChanged(const QString &errorMessage);
	PLSYoutubeLiveinfoData::Latency getUILatency() const;
};

#endif // PLSLIVEINFOYOUTUBE_H
