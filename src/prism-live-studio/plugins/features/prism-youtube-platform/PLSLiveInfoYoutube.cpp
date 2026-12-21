/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSLiveInfoYoutube.h"
#include "PLSAPICommon.h"
#include "ui_PLSLiveInfoYoutube.h"
#include "PLSYoutubeHelper.h"

#include <algorithm>

#include <QButtonGroup>
#include <QComboBox>
#include <QFile>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QTimer>
#include <QVBoxLayout>

#include <libprism.h>
#include <liblog.h>
#include <libutils-api.h>
#include <obs-frontend-api.h>
#include <pls-performance.h>

static const char *const liveInfoModule = "PLSLiveInfoYoutube";

constexpr int LATENCY_TOOLTIP_WIDTH = 510;

PLSLiveInfoYoutube::PLSLiveInfoYoutube(std::shared_ptr<YouTubePlatform> platform, QWidget *parent) : PLSLiveInfo(parent), ui(new Ui::PLSLiveInfoYoutube), m_platform(std::move(platform))
{
	PLS_INFO(liveInfoModule, "Youtube liveinfo Will show");
	PLS_PERFORMANCE_GLOBAL_START("setupUi", "BulidYoutubeLiveInfoWindow");
	obs_frontend_push_ui_translation(obs_module_get_string);
	ui->setupUi(this);
	obs_frontend_pop_ui_translation();
	PLS_PERFORMANCE_GLOBAL_END("setupUi");

	pls_use_css(this, {QStringLiteral("PLSLiveInfoYoutube")}, {QStringLiteral("Components")});
	PLSScheduleComboxConfig scheduleConfig;
	scheduleConfig.leftTimeText = trText("LiveInfo.schedule.left");
	scheduleConfig.recentlyStreamedText = trText("LiveInfo.vlive.schedule.Recently.streamed");
	scheduleConfig.thumbnailLoader = [](QObject *receiver, const QString &url, const PLSScheduleThumbnailCallback &callback) { PLSAPICommon::downloadImageAsync(receiver, url, callback); };
	ui->sPushButton->setConfig(scheduleConfig);
	ui->sPushButton->setFixedHeight(40);
	ui->lineEditTitle->setFixedHeight(40);
	ui->comboBoxPublic->setFixedHeight(40);
	ui->comboBoxCategory->setFixedHeight(40);
	auto scrollContentPolicy = ui->scrollAreaWidgetContents_2->sizePolicy();
	scrollContentPolicy.setHorizontalPolicy(QSizePolicy::Ignored);
	ui->scrollAreaWidgetContents_2->setSizePolicy(scrollContentPolicy);

	auto *latencyGroup = new QButtonGroup(this);
	latencyGroup->addButton(ui->radioButton_normal);
	latencyGroup->addButton(ui->radioButton_low);
	latencyGroup->addButton(ui->radioButton_ultraLow);
	ui->radioButton_normal->setChecked(true);

	auto *kidsGroup = new QButtonGroup(this);
	kidsGroup->addButton(ui->kidsRadioButton);
	kidsGroup->addButton(ui->notKidsRadioButton);

	setupLatencyHelpIcon();
	setupResolutionButton();
}

void PLSLiveInfoYoutube::setupLatencyHelpIcon()
{
	int row = -1;
	QFormLayout::ItemRole role = QFormLayout::LabelRole;
	ui->formLayout->getWidgetPosition(ui->latencyTitle, &row, &role);
	if (row < 0 || role != QFormLayout::LabelRole)
		return;

	auto *formLeftWidget = new QWidget(ui->midwidget);
	formLeftWidget->setObjectName(QStringLiteral("formLeftWidget"));
	auto *layout = new QHBoxLayout(formLeftWidget);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(5);

	ui->formLayout->removeWidget(ui->latencyTitle);
	ui->latencyTitle->setParent(formLeftWidget);
	ui->latencyTitle->setObjectName(QStringLiteral("formLeftWidget_title"));
	ui->latencyTitle->setWordWrap(true);
	layout->addWidget(ui->latencyTitle, 0, Qt::AlignLeft | Qt::AlignVCenter);

	auto *helpIcon = new QLabel(formLeftWidget);
	helpIcon->setObjectName(QStringLiteral("formLeftWidget_icon"));
	helpIcon->setCursor(Qt::PointingHandCursor);
	helpIcon->setToolTip(QStringLiteral("<div style=\"width:%1px; white-space:pre-wrap;\">%2</div>").arg(LATENCY_TOOLTIP_WIDTH).arg(trText("LiveInfo.latency.title.tip").toHtmlEscaped()));
	layout->addWidget(helpIcon, 0, Qt::AlignVCenter);
	layout->addStretch(1);

	ui->formLayout->setWidget(row, QFormLayout::LabelRole, formLeftWidget);
}

PLSLiveInfoYoutube::~PLSLiveInfoYoutube()
{
	delete ui;
}

QIcon PLSLiveInfoYoutube::channelIcon(bool isError) const
{
	if (m_platform)
		return m_platform->channelIcon(isError);
	return {};
}

void PLSLiveInfoYoutube::setupResolutionButton()
{
	auto *button = createOutputSettingGuideButton(ui->titleWidget, trText("ResolutionGuide.MainTitle"));
	ui->titleWidget->layout()->addWidget(button);
}

void PLSLiveInfoYoutube::showWarning(const QString &message)
{
	pls_alert_view(this, trText("Alert.Title"), message, {{QDialogButtonBox::Ok, QObject::tr("OK")}}, QDialogButtonBox::Ok);
}

void PLSLiveInfoYoutube::initUI()
{
	m_operationErrors.clear();
	m_liveInfoErrors.clear();
	m_retryOperation = RetryOperation::None;

	ui->sPushButton->setFocusPolicy(Qt::NoFocus);

	auto pPlatformYoutube = m_platform.get();
	pPlatformYoutube->liveInfoIsShowing();
	m_enteredID = pPlatformYoutube->getSelectData()._id;
	const bool isLiving = obs_frontend_streaming_active();
	ui->latencyRadioWidget->setEnabled(!isLiving);
	ui->textEditDescribe->setAcceptRichText(false);

	PLS_PERFORMANCE_GLOBAL_START("setupFirstUI and refresh ui", "BulidYoutubeLiveInfoWindow");
	setupFirstUI();
	PLS_PERFORMANCE_GLOBAL_END("setupFirstUI and refresh ui");
	ui->sPushButton->setButtonEnable(!isLiving);
	ui->thumbnailButton->setIsIgnoreMinSize(true);
	ui->thumbnailButton->setJPGImageMaxKB(2 * 1024);

	doUpdateOkState();
	refreshThumbnailButton();

	// pls_uistep_v2_auto_bind(this);
}

void PLSLiveInfoYoutube::setupFirstUI()
{
	PLSLiveInfo::setRequiredLabelText(ui->kidsLabel, trText("LiveInfo.Kids.Title"));
	PLSLiveInfo::setRequiredLabelText(ui->liveTitleLabel, trText("LiveInfo.base.Title"));
	ui->lineEditTitle->clear();
	ui->textEditDescribe->clear();

	ui->textEditDescribe->setPlaceholderText(trText("Live.info.Description"));
	ui->comboBoxPublic->clear();
	ui->comboBoxCategory->clear();
	refreshUI();

	connect(ui->sPushButton, &PLSScheduleCombox::pressed, this, &PLSLiveInfoYoutube::scheduleButtonClicked);
	connect(ui->sPushButton, &PLSScheduleCombox::menuItemClicked, this, &PLSLiveInfoYoutube::scheduleItemClick);
	connect(ui->kidsRadioButton, &QRadioButton::clicked, this, &PLSLiveInfoYoutube::setKidsRadioButtonClick);
	connect(ui->notKidsRadioButton, &QRadioButton::clicked, this, &PLSLiveInfoYoutube::setNotKidsRadioButtonClick);

	connect(ui->radioButton_normal, &QRadioButton::clicked, this, &PLSLiveInfoYoutube::refreshUltraTipLabelVisible);
	connect(ui->radioButton_low, &QRadioButton::clicked, this, &PLSLiveInfoYoutube::refreshUltraTipLabelVisible);
	connect(ui->radioButton_ultraLow, &QRadioButton::clicked, this, &PLSLiveInfoYoutube::refreshUltraTipLabelVisible);

	connect(ui->lineEditTitle, &QLineEdit::textChanged, this, &PLSLiveInfoYoutube::titleEdited, Qt::QueuedConnection);
	connect(ui->textEditDescribe, &QTextEdit::textChanged, this, &PLSLiveInfoYoutube::descriptionEdited, Qt::QueuedConnection);
	connect(ui->comboBoxPublic, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &PLSLiveInfoYoutube::doUpdateOkState);
	connect(ui->comboBoxCategory, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &PLSLiveInfoYoutube::doUpdateOkState);

	connect(ui->thumbnailButton, &PLSSelectImageButton::imageSelected, this, &PLSLiveInfoYoutube::onImageSelected);
	connect(ui->thumbnailButton, &PLSSelectImageButton::imageErrorChanged, this, &PLSLiveInfoYoutube::onImageErrorChanged);
}

void PLSLiveInfoYoutube::showEvent(QShowEvent *event)
{
	QFrame::showEvent(event);
	refreshUltraTipLabelVisible();
}

void PLSLiveInfoYoutube::resizeEvent(QResizeEvent *event)
{
	PLSLiveInfo::resizeEvent(event);
	refreshUltraTipLabelVisible();
}

void PLSLiveInfoYoutube::refreshLiveInfo()
{
	switch (m_retryOperation) {
	case RetryOperation::RefreshCategoryList:
	case RetryOperation::RefreshCurrentBroadcast:
		refreshAllLiveInfo(true);
		return;
	case RetryOperation::RefreshScheduleList:
		retryScheduleList();
		return;
	case RetryOperation::SaveLiveInfo:
		clearApiOperationError(RetryOperation::SaveLiveInfo);
		m_forceRetryNotification = true;
		saveLiveInfo(false);
		return;
	case RetryOperation::None:
		if (m_operationErrors.contains(RetryOperation::None))
			return;
		break;
	}
	refreshAllLiveInfo(false);
}

void PLSLiveInfoYoutube::refreshAllLiveInfo(bool forceNotify)
{
	m_isSwitchingSchedule = false;
	// Bump before initUI(): initUI() calls refreshThumbnailButton(), whose async download callback
	// checks this same generation -- it must see the generation this refresh is about to run under,
	// not the previous one, or the callback would always find itself immediately stale.
	const int generation = ++m_refreshGeneration;
	if (!m_initialized) {
		initUI();
		m_initialized = true;
	}
	showLoading();
	auto _onNextVideo = [this, generation, forceNotify](YoutubeErrorHandle::InfoResult result) {
		if (generation != m_refreshGeneration)
			return;
		m_platform->updateScheduleListAndSort();
		refreshUI();
		hideLoading();
		if (!result.success) {
			finishApiOperation(result, RetryOperation::RefreshCurrentBroadcast, "Live.Check.LiveInfo.Refresh.Failed", forceNotify);
			return;
		}
		finishApiOperation(result, RetryOperation::RefreshCurrentBroadcast, {}, forceNotify);
		doUpdateOkState();
	};
	m_platform->requestCategoryList(
		[_onNextVideo, this, generation, forceNotify](YoutubeErrorHandle::InfoResult result) {
			if (generation != m_refreshGeneration)
				return;
			if (!result.success) {
				hideLoading();
				finishApiOperation(result, RetryOperation::RefreshCategoryList, "Live.Check.LiveInfo.Refresh.Failed", forceNotify);
				return;
			}
			clearApiOperationError(RetryOperation::RefreshCategoryList);
			if (m_platform->getSelectData()._id.isEmpty()) {
				_onNextVideo(result);
				return;
			}
			m_platform->requestCurrentSelectData(_onNextVideo, this);
		},
		this);
}

void PLSLiveInfoYoutube::retryScheduleList()
{
	m_isSwitchingSchedule = false;
	const int generation = ++m_refreshGeneration;
	showLoading();
	m_platform->requestScheduleList(
		[this, generation](YoutubeErrorHandle::InfoResult result) {
			if (generation != m_refreshGeneration)
				return;
			hideLoading();
			if (result.success)
				reloadScheduleList();
			finishApiOperation(result, RetryOperation::RefreshScheduleList, "Live.Check.LiveInfo.Refresh.Failed", true);
		},
		this);
}

void PLSLiveInfoYoutube::loadScheduleSelection(const QString &selectID)
{
	const int generation = ++m_refreshGeneration;
	m_isSwitchingSchedule = true;
	++m_thumbnailGeneration;
	showLoading();
	const auto &schedules = m_platform->getScheduleDatas();
	const auto selected = std::find_if(schedules.begin(), schedules.end(), [&selectID](const auto &data) { return data._id == selectID; });
	if (selected == schedules.end()) {
		m_isSwitchingSchedule = false;
		hideLoading();
		finishApiOperation(YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_LoadLiveInfoFailed), RetryOperation::None, "Live.Check.LiveInfo.Refresh.Failed");
		return;
	}
	m_platform->requestScheduleLiveInfoData(
		*selected,
		[this, generation](YoutubeErrorHandle::InfoResult result, PLSYoutubeLiveinfoData data) {
			if (generation != m_refreshGeneration)
				return;
			if (result.success) {
				const auto &schedules = m_platform->getScheduleDatas();
				const bool exists = std::any_of(schedules.begin(), schedules.end(), [&data](const auto &schedule) { return schedule._id == data._id; });
				if (!exists) {
					result = YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_LoadLiveInfoFailed);
				} else {
					if (m_platform->getTempSelectData().isNormalLive)
						saveTempNormalDataWhenSwitch();
					m_platform->setTempSelectID(data._id);
					m_platform->getTempSelectDataRef() = std::move(data);
					clearApiOperationError(RetryOperation::None);
					m_thumbnailChanged = false;
					ui->thumDetailLabel->setHidden(true);
					ui->thumbnailButton->setPixmap(m_platform->getTempSelectData().pixMap);
					m_titleFormatError.clear();
					m_descriptionFormatError.clear();
					clearLiveInfoError(LiveInfoErrorSource::Image);
					refreshUI();
					doUpdateOkState();
				}
			}
			m_isSwitchingSchedule = false;
			hideLoading();
			finishApiOperation(result, RetryOperation::None, "Live.Check.LiveInfo.Refresh.Failed");
		},
		this);
}

QString PLSLiveInfoYoutube::platformErrorMessage(const YoutubeErrorHandle::InfoResult &result, const QString &fallbackKey) const
{
	return result.errorMessage.isEmpty() ? trText(fallbackKey.toUtf8().constData()) : result.errorMessage;
}

void PLSLiveInfoYoutube::clearApiOperationError(RetryOperation retryOperation)
{
	m_operationErrors.remove(retryOperation);
	if (m_retryOperation == retryOperation)
		m_retryOperation = RetryOperation::None;
	syncApiOperationError();
}

void PLSLiveInfoYoutube::syncApiOperationError()
{
	m_liveInfoErrors.remove(LiveInfoErrorSource::PlatformStatus);
	m_liveInfoErrors.remove(LiveInfoErrorSource::ApiOperation);
	if (m_operationErrors.isEmpty()) {
		m_retryOperation = RetryOperation::None;
		return;
	}

	if (!m_operationErrors.contains(m_retryOperation))
		m_retryOperation = m_operationErrors.lastKey();
	const auto result = m_operationErrors.value(m_retryOperation);
	const auto source = result.isTokenExpired ? LiveInfoErrorSource::PlatformStatus : LiveInfoErrorSource::ApiOperation;
	m_liveInfoErrors[source] = result.errorMessage;
}

void PLSLiveInfoYoutube::finishApiOperation(const YoutubeErrorHandle::InfoResult &result, RetryOperation retryOperation, const QString &fallbackKey, bool forceNotify)
{
	if (result.success) {
		m_operationErrors.remove(retryOperation);
		if (retryOperation == RetryOperation::SaveLiveInfo && !m_platform->isRestoringRehearsalSettings()) {
			for (auto it = m_operationErrors.begin(); it != m_operationErrors.end();) {
				if (it.value().isBroadcastInfoPreparing)
					it = m_operationErrors.erase(it);
				else
					++it;
			}
		}
	} else {
		auto classifiedResult = result;
		classifiedResult.errorMessage = platformErrorMessage(result, fallbackKey);
		m_operationErrors[retryOperation] = classifiedResult;
		m_retryOperation = retryOperation;
	}
	syncApiOperationError();
	Q_UNUSED(forceNotify)
	notifyLiveInfoState(true);
}

void PLSLiveInfoYoutube::setLiveInfoError(LiveInfoErrorSource source, const QString &errorMessage, RetryOperation retryOperation, bool forceNotify)
{
	if (errorMessage.isEmpty())
		m_liveInfoErrors.remove(source);
	else
		m_liveInfoErrors[source] = errorMessage;
	if (retryOperation != RetryOperation::None)
		m_retryOperation = retryOperation;
	Q_UNUSED(forceNotify)
}

void PLSLiveInfoYoutube::clearLiveInfoError(LiveInfoErrorSource source, bool forceNotify)
{
	m_liveInfoErrors.remove(source);
	Q_UNUSED(forceNotify)
}

QString PLSLiveInfoYoutube::currentErrorMessage() const
{
	if (m_liveInfoErrors.contains(LiveInfoErrorSource::PlatformStatus))
		return m_liveInfoErrors.value(LiveInfoErrorSource::PlatformStatus);
	if (m_liveInfoErrors.contains(LiveInfoErrorSource::ApiOperation))
		return m_liveInfoErrors.value(LiveInfoErrorSource::ApiOperation);
	return QString();
}

void PLSLiveInfoYoutube::notifyLiveInfoState(bool forceNotify)
{
	const QString errorMessage = currentErrorMessage();
	if (!forceNotify && m_hasNotifiedStatus && errorMessage == m_lastNotifiedError)
		return;
	m_hasNotifiedStatus = true;
	m_lastNotifiedError = errorMessage;
	const auto operationError = m_operationErrors.constFind(m_retryOperation);
	const bool tokenExpired = !errorMessage.isEmpty() && operationError != m_operationErrors.cend() && operationError.value().isTokenExpired;
	const bool canRetry = m_retryOperation != RetryOperation::None;
	emit liveInfoOperationFinished(errorMessage.isEmpty(), errorMessage, tokenExpired, canRetry);
}

void PLSLiveInfoYoutube::refreshUI()
{
	// PLS_DISABLE_UISTEP_V2(this);
	refreshRadios();
	refreshTitleDescri();
	refreshPrivacy();
	refreshSchedulePopButton();
	refreshCategory();
	refreshLatency();
}

void PLSLiveInfoYoutube::refreshTitleDescri()
{
	auto pPlatformYoutube = m_platform.get();
	auto &data = pPlatformYoutube->getTempSelectData();

	ui->lineEditTitle->setText(data.title);
	ui->lineEditTitle->setCursorPosition(0);
	ui->textEditDescribe->setText(data.description);
}

void PLSLiveInfoYoutube::refreshPrivacy()
{
	auto pPlatformYoutube = m_platform.get();
	const auto &data = pPlatformYoutube->getTempSelectData();
	ui->comboBoxPublic->clear();
	for (int i = 0; i < pPlatformYoutube->getPrivacyDatas().size(); i++) {
		QString localString = pPlatformYoutube->getPrivacyDatas()[i];
		ui->comboBoxPublic->addItem(localString);

		QString enString = pPlatformYoutube->getPrivacyEnglishDatas()[i];
		if (0 == enString.compare(data.privacyStatus, Qt::CaseInsensitive)) {
			ui->comboBoxPublic->setCurrentIndex(i);
		}
	}
}

void PLSLiveInfoYoutube::refreshLatency()
{
	auto pPlatformYoutube = m_platform.get();
	const auto &data = pPlatformYoutube->getTempSelectData();
	switch (data.latency) {
	case PLSYoutubeLiveinfoData::Latency::Normal:
		ui->radioButton_normal->setChecked(true);
		break;
	case PLSYoutubeLiveinfoData::Latency::Low:
		ui->radioButton_low->setChecked(true);
		break;
	case PLSYoutubeLiveinfoData::Latency::UltraLow:
		ui->radioButton_ultraLow->setChecked(true);
		break;
	default:
		break;
	}
	ui->radioButton_ultraLow->setEnabled(!data.isCaptions);
	refreshUltraTipLabelVisible();
}

void PLSLiveInfoYoutube::refreshCategory()
{
	auto pPlatformYoutube = m_platform.get();
	const auto &data = pPlatformYoutube->getTempSelectData();
	QString categoryID = data.categoryID;
	if (categoryID.isEmpty() && data.isNormalLive) {
		categoryID = kDefaultCategoryID;
	}
	ui->comboBoxCategory->clear();
	for (int i = 0; i < pPlatformYoutube->getCategoryDatas().size(); i++) {
		const auto &categoryData = pPlatformYoutube->getCategoryDatas()[i];
		ui->comboBoxCategory->addItem(categoryData.title);
		if (0 == categoryData._id.compare(categoryID, Qt::CaseInsensitive)) {
			ui->comboBoxCategory->setCurrentIndex(i);
		}
	}
	if (ui->comboBoxCategory->currentIndex() < 0 && !pPlatformYoutube->getCategoryDatas().empty()) {
		int defaultIndex = 0;
		for (int i = 0; i < pPlatformYoutube->getCategoryDatas().size(); i++) {
			if (0 == pPlatformYoutube->getCategoryDatas()[i]._id.compare(kDefaultCategoryID, Qt::CaseInsensitive)) {
				defaultIndex = i;
				break;
			}
		}
		ui->comboBoxCategory->setCurrentIndex(defaultIndex);
	}
}

void PLSLiveInfoYoutube::refreshSchedulePopButton()
{
	const auto &data = m_platform->getTempSelectData();

	QString title(data.title);
	if (data.isNormalLive) {
		title = trText("LiveInfo.Youtube.New");
	}
	ui->sPushButton->setupButton(title, data.startTimeShort);
}

void PLSLiveInfoYoutube::saveTempNormalDataWhenSwitch() const
{
	PLSYoutubeLiveinfoData &tempData = m_platform->getTempNormalData();
	tempData.title = ui->lineEditTitle->text();
	tempData.description = ui->textEditDescribe->toPlainText();
	size_t cateCount = m_platform->getCategoryDatas().size();
	if (cateCount > 0 && cateCount > ui->comboBoxCategory->currentIndex()) {
		tempData.categoryID = m_platform->getCategoryDatas()[ui->comboBoxCategory->currentIndex()]._id;
	} else {
		PLS_WARN(liveInfoModule, "category size invalid. all count:%d, currentIndex:%d", cateCount, ui->comboBoxCategory->currentIndex());
		tempData.categoryID = kDefaultCategoryID;
	}
	tempData.privacyStatus = m_platform->getPrivacyEnglishDatas()[ui->comboBoxPublic->currentIndex()];

	tempData.latency = getUILatency();
	tempData.isForKids = ui->kidsRadioButton->isChecked();
	tempData.pixMap = ui->thumbnailButton->getOriginalPixmap();
}

PLSYoutubeLiveinfoData PLSLiveInfoYoutube::buildUIDataFromForm() const
{
	PLSYoutubeLiveinfoData uiData = m_platform->getTempSelectData();
	uiData.title = ui->lineEditTitle->text();
	uiData.description = ui->textEditDescribe->toPlainText();
	uiData.latency = getUILatency();
	uiData.pixMap = ui->thumbnailButton->getOriginalPixmap();
	return uiData;
}

bool PLSLiveInfoYoutube::hasLiveInfoChanges() const
{
	if (m_isSwitchingSchedule || m_platform->isRestoringRehearsalSettings())
		return true;

	if (m_thumbnailChanged)
		return true;

	if (m_enteredID != m_platform->getTempSelectID())
		return true;

	const auto &selectedData = m_platform->getSelectData();
	const auto &tempSelectedData = m_platform->getTempSelectData();
	if (selectedData.isNormalLive && selectedData.title.trimmed().isEmpty() && tempSelectedData.isNormalLive)
		return true;

	PLSYoutubeLiveinfoData uiData = buildUIDataFromForm();
	return m_platform->isModifiedWithNewData(ui->comboBoxCategory->currentIndex(), ui->comboBoxPublic->currentIndex(), ui->kidsRadioButton->isChecked(), ui->notKidsRadioButton->isChecked(),
						 &uiData);
}

void PLSLiveInfoYoutube::cancelPendingLiveInfoRequests()
{
	++m_refreshGeneration;
	++m_saveGeneration;
	++m_thumbnailGeneration;
	m_isSavingLiveInfo = false;
	m_isSwitchingSchedule = false;
	hideLoading();
}

void PLSLiveInfoYoutube::saveLiveInfo(bool isPrepareLive)
{
	if (m_isSwitchingSchedule) {
		const QString errorMessage = trText("LiveInfo.BroadcastInfo.Loading");
		{
			// A switch completing inside the modal must not be mistaken for a successful save.
			const QSignalBlocker blocker(this);
			pls_alert_view(this, trText("Alert.Title"), errorMessage, {{QDialogButtonBox::Ok, trText("OK")}}, QDialogButtonBox::Ok);
			pls_check_app_exiting();
		}
		emit liveInfoSaveAlertHandled({errorMessage});
		notifyLiveInfoState(true);
		m_forceRetryNotification = false;
		return;
	}
	if (m_platform->isRestoringRehearsalSettings()) {
		const auto result = YoutubeErrorHandle::getAlertStringByCustomName(PLSErrCustomKey_BroadcastInfoPreparing);
		YoutubeErrorHandle::showAlert(result, this);
		emit liveInfoSaveAlertHandled({result.errorMessage});
		return;
	}

	// A failed attempt to switch to B must not prevent saving the unchanged selection A.
	clearApiOperationError(RetryOperation::None);
	updateFormErrors();
	if (!isFormValid()) {
		notifyLiveInfoState(true);
		m_forceRetryNotification = false;
		return;
	}
	if (m_isSavingLiveInfo) {
		PLS_INFO(liveInfoModule, "Youtube ignore OK Button Click, because is loading");
		return;
	}
	m_isSavingLiveInfo = true;

	auto pPlatformYoutube = m_platform.get();
	const int generation = ++m_saveGeneration;
	const int thumbnailGeneration = m_thumbnailGeneration;

	const bool forceNotify = m_forceRetryNotification;
	m_forceRetryNotification = false;
	const QPointer<PLSLiveInfoYoutube> guard(this);
	auto _onNext = [guard, generation, thumbnailGeneration, forceNotify](YoutubeErrorHandle::InfoResult result) {
		if (!guard || generation != guard->m_saveGeneration)
			return;
		guard->m_isSavingLiveInfo = false;
		const bool clearThumbnailChanged = result.success && thumbnailGeneration == guard->m_thumbnailGeneration;
		if (clearThumbnailChanged)
			guard->m_thumbnailChanged = false;
		PLS_INFO(liveInfoModule, "Youtube liveinfo Save %s", (result.success ? "succeed" : "failed"));
		guard->finishApiOperation(result, RetryOperation::SaveLiveInfo, "Live.Check.LiveInfo.Update.Error.Failed", forceNotify);
	};

	PLSYoutubeLiveinfoData uiData = buildUIDataFromForm();
	bool isNeedUpdate = pPlatformYoutube->isModifiedWithNewData(ui->comboBoxCategory->currentIndex(), ui->comboBoxPublic->currentIndex(), ui->kidsRadioButton->isChecked(),
								    ui->notKidsRadioButton->isChecked(), &uiData);
	pPlatformYoutube->saveSettings(_onNext, isNeedUpdate, m_thumbnailChanged, uiData, this, isPrepareLive);
}

void PLSLiveInfoYoutube::scheduleButtonClicked()
{
	if (!ui->sPushButton->getMenuHide()) {
		return;
	}
	auto pPlatformYoutube = m_platform.get();

	m_vecItemDatas.clear();
	for (int i = 0; i < 1; i++) {
		PLSScheComboxItemData data;
		data.title = trText("LiveInfo.live.loading.scheduled");
		data.type = PLSScheComboxItemType::Ty_Loading;
		m_vecItemDatas.push_back(data);
	}

	auto _onNext = [this](YoutubeErrorHandle::InfoResult result) {
		if (ui->sPushButton == nullptr || ui->sPushButton->getMenuHide()) {
			finishApiOperation(result, RetryOperation::RefreshScheduleList, "Live.Check.LiveInfo.Refresh.Failed");
			return;
		}

		if (result.success) {
			reloadScheduleList();
		} else {
			ui->sPushButton->hideScheduleMenu();
		}
		finishApiOperation(result, RetryOperation::RefreshScheduleList, "Live.Check.LiveInfo.Refresh.Failed");
	};

	if (nullptr != pPlatformYoutube) {
		pPlatformYoutube->requestScheduleList(_onNext, ui->sPushButton);
	}

	ui->sPushButton->showScheduleMenu(m_vecItemDatas);
}

void PLSLiveInfoYoutube::scheduleItemClick(const QString selectID)
{
	for (const auto &data : m_vecItemDatas) {
		if (data._id != selectID) {
			continue;
		}

		PLSScheComboxItemType type = data.type;
		if (type != PLSScheComboxItemType::Ty_Schedule && type != PLSScheComboxItemType::Ty_NormalLive) {
			break;
		}

		auto pPlatformYoutube = m_platform.get();

		if (pPlatformYoutube->getTempSelectID().compare(selectID) == 0) {
			break;
		}

		if (selectID.isEmpty()) {
			++m_refreshGeneration;
			m_isSwitchingSchedule = false;
			pPlatformYoutube->setTempSelectID(selectID);
			clearApiOperationError(RetryOperation::None);
			refreshThumbnailButton();
			refreshUI();
			hideLoading();
			break;
		}
		loadScheduleSelection(selectID);
		break;
	}
}

void PLSLiveInfoYoutube::reloadScheduleList()
{
	m_vecItemDatas.clear();
	auto pPlatformYoutube = m_platform.get();
	for (const auto &data : pPlatformYoutube->getScheduleDatas()) {
		PLSScheComboxItemData scheData;
		scheData.title = data.title;
		scheData._id = data._id;
		scheData.type = PLSScheComboxItemType::Ty_Schedule;
		scheData.time = data.startTimeUTC;
		scheData.timeStamp = data.timeStamp;
		scheData.platformName = QStringLiteral("youtube");
		if (data._id != pPlatformYoutube->getTempSelectID()) {
			m_vecItemDatas.push_back(scheData);
		}
	}

	if (!pPlatformYoutube->getTempSelectData().isNormalLive) {
		PLSScheComboxItemData normalData;
		normalData._id.clear();
		normalData.title = trText("LiveInfo.Youtube.New");
		normalData.time = trText("LiveInfo.Youtube.New");
		normalData.type = PLSScheComboxItemType::Ty_NormalLive;
		m_vecItemDatas.insert(m_vecItemDatas.begin(), normalData);
	}

	if (m_vecItemDatas.empty()) {
		PLSScheComboxItemData normalData;
		normalData._id.clear();
		normalData.title = trText("LiveInfo.Youtube.New");
		normalData.time = trText("LiveInfo.Youtube.no.scheduled");
		normalData.type = PLSScheComboxItemType::Ty_Placeholder;
		m_vecItemDatas.insert(m_vecItemDatas.begin(), normalData);
	}

	ui->sPushButton->showScheduleMenu(m_vecItemDatas);
}

PLSLiveInfoYoutube::RequiredFieldValidation PLSLiveInfoYoutube::validateRequiredFields() const
{
	if (ui->lineEditTitle->text().trimmed().isEmpty())
		return {false, trText("LiveInfo.Validation.Title.Required")};
	if (m_platform->getCategoryDatas().empty() || ui->comboBoxCategory->currentIndex() < 0)
		return {false, trText("LiveInfo.Validation.Category.Invalid")};
	if (ui->comboBoxPublic->currentIndex() < 0)
		return {false, trText("LiveInfo.Validation.Privacy.Invalid")};
	if (!ui->kidsRadioButton->isChecked() && !ui->notKidsRadioButton->isChecked())
		return {false, trText("LiveInfo.Validation.Kids.Required")};
	return {true, {}};
}

bool PLSLiveInfoYoutube::isFormValid() const
{
	const auto validation = validateRequiredFields();
	return !m_isSwitchingSchedule && validation.valid && !m_liveInfoErrors.contains(LiveInfoErrorSource::PlatformStatus) && !m_liveInfoErrors.contains(LiveInfoErrorSource::StartCondition) &&
	       !m_liveInfoErrors.contains(LiveInfoErrorSource::FieldFormat) && !m_liveInfoErrors.contains(LiveInfoErrorSource::Image);
}

void PLSLiveInfoYoutube::doUpdateOkState()
{
	updateFormErrors();
}

bool PLSLiveInfoYoutube::validateLiveInfo()
{
	// Defer the pending switch to saveLiveInfo(), which owns its loading alert.
	if (m_isSwitchingSchedule)
		return true;
	return !ui->lineEditTitle->text().trimmed().isEmpty();
}

void PLSLiveInfoYoutube::updateFormErrors()
{
	const auto validation = validateRequiredFields();
	if (validation.valid)
		m_liveInfoErrors.remove(LiveInfoErrorSource::RequiredField);
	else
		m_liveInfoErrors[LiveInfoErrorSource::RequiredField] = validation.errorMessage;

	const QString formatError = !m_titleFormatError.isEmpty() ? m_titleFormatError : m_descriptionFormatError;
	if (formatError.isEmpty())
		m_liveInfoErrors.remove(LiveInfoErrorSource::FieldFormat);
	else
		m_liveInfoErrors[LiveInfoErrorSource::FieldFormat] = formatError;

	m_liveInfoErrors.remove(LiveInfoErrorSource::StartCondition);
}

void PLSLiveInfoYoutube::refreshRadios()
{
	const auto &data = m_platform->getTempSelectData();

	if (data.isForKids) {
		ui->kidsRadioButton->setChecked(true);
	} else {
		ui->notKidsRadioButton->setChecked(true);
	}
}

void PLSLiveInfoYoutube::setKidsRadioButtonClick(bool)
{
	PLS_UI_STEP(liveInfoModule, __FUNCTION__, ACTION_CLICK);
	doUpdateOkState();
}

void PLSLiveInfoYoutube::setNotKidsRadioButtonClick(bool)
{
	PLS_UI_STEP(liveInfoModule, __FUNCTION__, ACTION_CLICK);
	doUpdateOkState();
}

void PLSLiveInfoYoutube::refreshUltraTipLabelVisible()
{
	const bool isUltra = ui->radioButton_ultraLow->isChecked();
	ui->ultraLowTipLabel->setHidden(!isUltra);
	if (isUltra) {
		int labelWidth = ui->ultraLowTipLabel->width();
		if (labelWidth <= 0) {
			const int radioWidth = ui->radioButton_normal->sizeHint().width() + ui->radioButton_low->sizeHint().width() + ui->radioButton_ultraLow->sizeHint().width() + 45;
			labelWidth = qMax(180, ui->latencyRadioWidget->width() - radioWidth);
		}
		const QRect textRect = ui->ultraLowTipLabel->fontMetrics().boundingRect(QRect(0, 0, labelWidth, 0), Qt::TextWordWrap, ui->ultraLowTipLabel->text());
		const int reqHeight = qMax(ui->radioButton_ultraLow->sizeHint().height(), textRect.height() + 4);
		ui->ultraLowTipLabel->setMinimumHeight(reqHeight);
	} else {
		ui->ultraLowTipLabel->setMinimumHeight(0);
	}
	ui->ultraLowTipLabel->updateGeometry();
	ui->latencyRadioWidget->updateGeometry();
}

void PLSLiveInfoYoutube::refreshThumbnailButton()
{
	m_thumbnailChanged = false;
	ui->thumDetailLabel->setHidden(true);
	const auto &data = m_platform->getTempSelectData();
	ui->thumbnailButton->setPixmap(data.pixMap);
	const int generation = ++m_thumbnailGeneration;
	m_platform->downloadThumImage(
		[this, generation]() {
			if (generation != m_thumbnailGeneration)
				return;
			ui->thumbnailButton->setPixmap(m_platform->getTempSelectData().pixMap);
		},
		data.thumbnailUrl, ui->thumbnailButton);
}

void PLSLiveInfoYoutube::onImageSelected(const QString &imageFilePath)
{
	const bool pathEmpty = imageFilePath.isEmpty();
	const bool pixmapNull = ui->thumbnailButton->getOriginalPixmap().isNull();
	if (pathEmpty)
		return;
	if (pixmapNull) {
		if (QFile::exists(imageFilePath))
			QFile::remove(imageFilePath);
		return;
	}

	++m_thumbnailGeneration;
	m_thumbnailChanged = true;
	if (QFile::exists(imageFilePath)) {
		QFile::remove(imageFilePath);
	}
	clearLiveInfoError(LiveInfoErrorSource::Image);
	doUpdateOkState();
}

void PLSLiveInfoYoutube::onImageErrorChanged(const QString &errorMessage)
{
	setLiveInfoError(LiveInfoErrorSource::Image, errorMessage);
	doUpdateOkState();
}

PLSYoutubeLiveinfoData::Latency PLSLiveInfoYoutube::getUILatency() const
{
	auto _latency = PLSYoutubeLiveinfoData::Latency::Low;
	if (ui->radioButton_normal->isChecked()) {
		_latency = PLSYoutubeLiveinfoData::Latency::Normal;
	} else if (ui->radioButton_low->isChecked()) {
		_latency = PLSYoutubeLiveinfoData::Latency::Low;
	} else {
		_latency = PLSYoutubeLiveinfoData::Latency::UltraLow;
	}
	return _latency;
}

void PLSLiveInfoYoutube::titleEdited()
{
	static const int YoutubeTitleLengthLimit = 100;
	QString newText = ui->lineEditTitle->text();

	bool isLargeToMax = false;
	if (newText.length() > YoutubeTitleLengthLimit) {
		isLargeToMax = true;
		newText = newText.left(YoutubeTitleLengthLimit);
	}

	bool isContainSpecial = false;
	//this must use origin text to check special string
	if (ui->lineEditTitle->text().contains("<") || ui->lineEditTitle->text().contains(">")) {
		isContainSpecial = true;
		newText = newText.replace("<", "");
		newText = newText.replace(">", "");
	}
	if (newText.compare(ui->lineEditTitle->text()) != 0) {
		QSignalBlocker signalBlocker(ui->lineEditTitle);
		ui->lineEditTitle->setText(newText);
	}
	m_titleFormatError.clear();
	doUpdateOkState();
	if (isLargeToMax) {
		showWarning(trText("LiveInfo.Title.Length.Check.arg").arg(YoutubeTitleLengthLimit).arg(m_platform->displayName()));
	} else if (isContainSpecial) {
		showWarning(trText("LiveInfo.Youtube.Title.Contain.Special.Text"));
	}
}

void PLSLiveInfoYoutube::descriptionEdited()
{
	static const int YoutubeDescribeLengthLimit = 5000;

	if (ui->textEditDescribe->toPlainText().length() > YoutubeDescribeLengthLimit) {
		QSignalBlocker signalBlocker(ui->textEditDescribe);
		ui->textEditDescribe->setText(ui->textEditDescribe->toPlainText().left(YoutubeDescribeLengthLimit));
		m_descriptionFormatError.clear();
		showWarning(trText("LiveInfo.Youtube.Description.Length.Check.arg").arg(m_platform->displayName()));
	} else {
		m_descriptionFormatError.clear();
	}

	doUpdateOkState();
}
