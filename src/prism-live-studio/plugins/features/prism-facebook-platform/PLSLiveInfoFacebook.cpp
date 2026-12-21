/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSLiveInfoFacebook.h"
#include "FacebookChannel.h"
#include "FacebookPlatform.h"
#include "ui_PLSLiveInfoFacebook.h"

#include <FrontendStreamingState.h>
#include <IChannelDashboard.h>
#include <PluginCSS.h>
#include <libprism.h>
#include <libutils-api.h>
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <QDialogButtonBox>
#include <QNetworkReply>
#include <QPair>
#include <QSignalBlocker>
#include <QShowEvent>

#include <array>
#include <vector>

namespace {

static constexpr auto MODULE_PlatformService = "PlatformService";

bool isFacebookTokenExpiredError(const pls::FacebookCommon::RequestError &error)
{
	return error.apiType == pls::FacebookCommon::PLSAPIFacebookType::PLSFacebookInvalidAccessToken;
}

} // namespace

#define IsTimelineObject m_selectedFirstObjectId == PublicObjectId
#define IsTimelinePublic m_selectedSecondObjectId == TimelinePublicId
#define IsPageObjectFlags m_selectedFirstObjectId == PageObjectId
#define IsLiving FacebookCommon::isLiving()
const int TITLE_MAX_LENGTH = 250;

namespace pls {

PLSLiveInfoFacebook::PLSLiveInfoFacebook(const std::shared_ptr<FacebookPlatform> &platform, QWidget *parent) : PLSLiveInfo(parent), m_platform(platform), ui(new Ui::PLSLiveInfoFacebook)
{
	ui->setupUi(this);
	pls_use_css(this, {QStringLiteral("PLSLiveInfoFacebookcommon")});

	PLSLiveInfo::setRequiredLabelText(ui->labelOpen, moduleText("facebook.liveinfo.Public.Title", "Public"));
	ui->labelTitle->setText(moduleText("LiveInfo.base.Title", "Title"));
	ui->titleField->setPlaceholderText(moduleText("liveinfo.title.placeholder", "Add a title. (Optional)"));
	ui->labelDescription->setText(moduleText("LiveInfo.Base.Description", "Description"));
	ui->descriptionTitle->setPlaceholderText(moduleText("Live.info.Description", "Add a description. (Optional)"));

	if (auto *guideButton = createOutputSettingGuideButton(ui->titleWidget, moduleText("ResolutionGuide.MainTitle", "Output setting guide")))
		ui->guideLayout->addWidget(guideButton, 0, Qt::AlignRight | Qt::AlignTop);

	initComboBoxList();

	connect(
		ui->titleField, &QLineEdit::textChanged, this,
		[this](const QString &inputText) {
			if (QByteArray output = inputText.toUtf8(); output.size() > TITLE_MAX_LENGTH) {
				int truncateAt = 0;
				for (int i = TITLE_MAX_LENGTH; i > 0; i--) {
					if ((output[i] & 0xC0) != 0x80) {
						truncateAt = i;
						break;
					}
				}
				output.truncate(truncateAt);
				QSignalBlocker signalBlocker(ui->titleField);
				ui->titleField->setText(QString::fromUtf8(output));
				pls_alert_view(this, moduleText("facebook.alert.title", "Alert"),
					       moduleText("facebook.liveinfo.title.max.length", "You've exceeded the max character count allowed for Facebook titles."),
					       {{QDialogButtonBox::Ok, moduleText("facebook.alert.ok", "OK")}}, QDialogButtonBox::Ok);
				return;
			}
		},
		Qt::QueuedConnection);

	loadChannelState();

	connectLiveSessionSignals();

	updateUI();
}

PLSLiveInfoFacebook::~PLSLiveInfoFacebook()
{
	delete ui;
}

void PLSLiveInfoFacebook::showEvent(QShowEvent *event)
{
	PLSLiveInfo::showEvent(event);
	loadInitialLiveInfo();
}

void PLSLiveInfoFacebook::connectLiveSessionSignals()
{
	if (auto *bus = pls_event_bus()) {
		connect(bus, &pls::EventBus::prismLiveStarted, this, [this](bool, bool) { updateUI(); });
		connect(bus, &pls::EventBus::prismLiveStartFailed, this, [this] { updateUI(); });
		connect(bus, &pls::EventBus::prismLiveEnded, this, [this] { updateUI(); });
	}
}

void PLSLiveInfoFacebook::handleFacebookApiError(FacebookLiveInfoOperation operation, const FacebookCommon::RequestError &error)
{
	m_lastFailedOperation = operation;
	QString message = FacebookCommon::handleRequestFunctionType(error.apiType);
	if (message.isEmpty()) {
		if (operation == FacebookLiveInfoOperation::GetMyPageList)
			message = moduleText("facebook.liveinfo.load.failed", "Failed to load Facebook information.");
		else if (operation == FacebookLiveInfoOperation::FetchLiveVideoInfo)
			message = moduleText("LiveInfo.live.common.error", "Failed to update the live information.");
	}
	if (message.isEmpty())
		message = moduleText("LiveInfo.live.common.error", "Failed to update the live information.");
	emit liveInfoOperationFinished(false, message, isFacebookTokenExpiredError(error));
}

void PLSLiveInfoFacebook::handleFacebookApiSuccess(FacebookLiveInfoOperation operation)
{
	if (m_lastFailedOperation != FacebookLiveInfoOperation::None && m_lastFailedOperation != operation)
		return;
	m_lastFailedOperation = FacebookLiveInfoOperation::None;
	emit liveInfoOperationFinished(true, {});
}

void PLSLiveInfoFacebook::loadChannelState()
{
	if (!m_platform)
		return;

	const auto channels = m_platform->getChannels();
	if (channels.isEmpty())
		return;

	if (const auto fbChannel = std::dynamic_pointer_cast<FacebookChannel>(channels.first())) {
		m_channel = fbChannel;
		m_lastSavedData = fbChannel->getLiveInfoData();
		m_selectedFirstObjectId = m_lastSavedData.firstObjectId;
		m_selectedSecondObjectId = m_lastSavedData.secondObjectId;
	}
}

void PLSLiveInfoFacebook::initComboBoxList()
{
	connect(ui->shareFirstObject, &PLSScheduleCombox::pressed, this, &PLSLiveInfoFacebook::showPrimarySelectorMenu);
	connect(ui->shareFirstObject, &PLSScheduleCombox::menuItemDataClicked, this, [this](const PLSScheComboxItemData &item) {
		const QString id = item._id;
		if (id == m_selectedFirstObjectId)
			return;
		++m_pagePermissionGeneration;
		m_selectedFirstObjectId = id;
		ui->shareFirstObject->setText(item.title);
		m_lastFailedOperation = FacebookLiveInfoOperation::None;

		if (id == PublicObjectId) {
			ui->shareSecondObject->setText(TimelinePublicName);
			m_selectedSecondObjectId = TimelinePublicId;
		} else if (id == PageObjectId) {
			ui->shareSecondObject->setText(PAGE_COMBOX_DEFAULT_TEXT);
			m_selectedSecondObjectId.clear();
		}
	});

	connect(ui->shareSecondObject, &PLSScheduleCombox::pressed, this, &PLSLiveInfoFacebook::showSecondarySelectorMenu);
	connect(ui->shareSecondObject, &PLSScheduleCombox::menuItemDataClicked, this, [this](const PLSScheComboxItemData &item) {
		m_selectedSecondObjectId = item._id;
		ui->shareSecondObject->setText(item.title);
	});
}

void PLSLiveInfoFacebook::refreshLiveInfo()
{
	if (m_initialLoadPending)
		return;

	switch (m_lastFailedOperation) {
	case FacebookLiveInfoOperation::GetMyPageList:
		if (IsPageObjectFlags) {
			getMyPageListRequestAndCheckPermission(false);
			return;
		}
		break;
	case FacebookLiveInfoOperation::UpdateLiveVideo:
		saveLiveInfo(false);
		return;
	case FacebookLiveInfoOperation::FetchLiveVideoInfo: {
		if (!IsLiving) {
			handleFacebookApiSuccess(FacebookLiveInfoOperation::FetchLiveVideoInfo);
			return;
		}
		const FacebookLiveInfoData requestData = currentChannelData();
		refreshLiveSessionInfo(requestData);
		return;
	}
	case FacebookLiveInfoOperation::None:
	case FacebookLiveInfoOperation::FetchPublishTargets:
		break;
	}

	emit liveInfoOperationFinished(true, {});
}

void PLSLiveInfoFacebook::loadInitialLiveInfo()
{
	if (!m_initialLoadPending)
		return;

	m_initialLoadPending = false;

	if (!IsLiving) {
		emit liveInfoOperationFinished(true, {});
		return;
	}

	const FacebookLiveInfoData requestData = currentChannelData();
	const bool isTimeline = requestData.isTimeline();
	if (requestData.liveId.isEmpty() || (isTimeline && requestData.videoId.isEmpty())) {
		emit liveInfoOperationFinished(true, {});
		return;
	}

	refreshLiveSessionInfo(requestData);
}

void PLSLiveInfoFacebook::refreshLiveSessionInfo(const FacebookLiveInfoData &requestData)
{

	if (!m_platform) {
		const FacebookCommon::RequestError error{
			FacebookCommon::PLSAPIGetLiveVideoTitleDescRequest, moduleText("facebook.liveinfo.load.failed", "Failed to load Facebook information."), false, QNetworkReply::NoError, {}, 0};
		handleFacebookApiError(FacebookLiveInfoOperation::FetchLiveVideoInfo, error);
		return;
	}

	const bool isTimeline = requestData.isTimeline();
	QString accessToken = m_platform->accessToken();
	if (requestData.isPage()) {
		accessToken = m_platform->pageAccessToken(requestData.secondObjectId);
	}

	const QString videoId = requestData.videoId;
	const QString liveId = requestData.liveId;

	if (accessToken.isEmpty() || liveId.isEmpty() || (isTimeline && videoId.isEmpty())) {
		const FacebookCommon::RequestError error{
			FacebookCommon::PLSAPIGetLiveVideoTitleDescRequest, moduleText("facebook.liveinfo.load.failed", "Failed to load Facebook information."), false, QNetworkReply::NoError, {}, 0};
		handleFacebookApiError(FacebookLiveInfoOperation::FetchLiveVideoInfo, error);
		return;
	}

	showLoading();
	const quint64 refreshGeneration = ++m_refreshGeneration;
	QPointer<PLSLiveInfoFacebook> guard(this);
	PLSFaceBookRquest->getLiveVideoTitleDesRequest(
		liveId, accessToken,
		[guard, requestData, accessToken, videoId, isTimeline, refreshGeneration](bool success, const QString &title, const QString &description, const FacebookCommon::RequestError &error) {
			if (!guard || refreshGeneration != guard->m_refreshGeneration)
				return;

			if (!success) {
				guard->hideLoading();
				guard->handleFacebookApiError(FacebookLiveInfoOperation::FetchLiveVideoInfo, error);
				return;
			}

			FacebookLiveInfoData refreshedData = requestData;
			refreshedData.title = title;
			refreshedData.description = description;

			if (!isTimeline) {
				if (const auto channel = guard->m_channel.lock())
					channel->updateSettings([refreshedData](auto &data) { data = refreshedData; });
				guard->m_lastSavedData = refreshedData;
				guard->updateUI();
				guard->hideLoading();
				guard->handleFacebookApiSuccess(FacebookLiveInfoOperation::FetchLiveVideoInfo);
				return;
			}

			PLSFaceBookRquest->getTimelinePrivacyRequest(videoId, accessToken,
								     [guard, refreshedData, refreshGeneration](bool privacySuccess, const QString &privacyId,
													       const FacebookCommon::RequestError &privacyError) mutable {
									     if (!guard || refreshGeneration != guard->m_refreshGeneration)
										     return;

									     if (!privacySuccess) {
										     guard->hideLoading();
										     guard->handleFacebookApiError(FacebookLiveInfoOperation::FetchLiveVideoInfo, privacyError);
										     return;
									     }

									     refreshedData.secondObjectId = privacyId;
									     refreshedData.secondObjectName = refreshedData.getTimelineSecondObjectName();
									     if (const auto channel = guard->m_channel.lock())
										     channel->updateSettings([refreshedData](auto &data) { data = refreshedData; });
									     guard->m_lastSavedData = refreshedData;
									     guard->updateUI();
									     guard->hideLoading();
									     guard->handleFacebookApiSuccess(FacebookLiveInfoOperation::FetchLiveVideoInfo);
								     });
		});
}

QIcon PLSLiveInfoFacebook::channelIcon(bool isError) const
{
	if (m_platform)
		return m_platform->channelIcon(isError);
	return QIcon(isError ? QStringLiteral("prism-facebook-platform:images/ic_logo_facebook_error.svg") : QStringLiteral("prism-facebook-platform:images/ic_logo_facebook.svg"));
}

bool PLSLiveInfoFacebook::validateLiveInfo()
{
	QString newPrivacy = ui->shareSecondObject->getText();
	if (newPrivacy == PAGE_COMBOX_DEFAULT_TEXT) {
		return false;
	}
	return true;
}

bool PLSLiveInfoFacebook::hasLiveInfoChanges() const
{
	const auto channel = m_channel.lock();
	if (!channel)
		return false;

	if (m_lastSavedData.firstObjectId != m_selectedFirstObjectId) {
		return true;
	}

	if (m_lastSavedData.secondObjectId != m_selectedSecondObjectId) {
		return true;
	}

	QString oldTitle = m_lastSavedData.title;
	if (QString newTitle = ui->titleField->text(); oldTitle != newTitle) {
		return true;
	}

	QString oldDescription = m_lastSavedData.description;
	if (QString newDescription = ui->descriptionTitle->toPlainText(); oldDescription != newDescription) {
		return true;
	}

	return false;
}

void PLSLiveInfoFacebook::saveLiveInfo(bool isPrepareLive)
{
	Q_UNUSED(isPrepareLive);
	// Page-list callbacks share the save-completion signal and must not finish an in-flight save.
	++m_pagePermissionGeneration;
	const QString validationMessage = moduleText("facebook.liveinfo.validation.failed", "Please select a valid Facebook publish target.");
	if (!validateLiveInfo()) {
		emit liveInfoOperationFinished(false, validationMessage);
		return;
	}

	const auto channel = m_channel.lock();
	if (!channel || !m_platform) {
		emit liveInfoOperationFinished(false, moduleText("LiveInfo.live.common.error", "Failed to update the live information."));
		return;
	}

	FacebookLiveInfoData currentData = channel->getLiveInfoData();
	currentData.firstObjectId = m_selectedFirstObjectId;
	currentData.firstObjectName = currentData.getFirstObjectName();
	currentData.secondObjectName = ui->shareSecondObject->getText();
	currentData.secondObjectId = m_selectedSecondObjectId;
	currentData.title = ui->titleField->text();
	currentData.description = ui->descriptionTitle->toPlainText();
	if (currentData.isPage()) {
		const QString pageName = m_platform->pageName(currentData.secondObjectId);
		if (!pageName.isEmpty())
			currentData.secondObjectName = pageName;
	}

	if (IsLiving && (!currentData.liveId.isEmpty() || !currentData.videoId.isEmpty())) {
		const QString accessToken = currentData.isPage() ? m_platform->pageAccessToken(currentData.secondObjectId) : m_platform->accessToken();
		if (accessToken.isEmpty()) {
			const FacebookCommon::RequestError error{FacebookCommon::PLSAPIUpdateFacebookLiving, QStringLiteral("Facebook access token is empty."), false, QNetworkReply::NoError, {}, 0};
			handleFacebookApiError(FacebookLiveInfoOperation::UpdateLiveVideo, error);
			return;
		}
		QPointer<PLSLiveInfoFacebook> guard(this);
		PLSFaceBookRquest->updateFacebookLiving(accessToken, currentData, [guard, currentData](bool success, const FacebookCommon::RequestError &apiError) {
			if (!guard)
				return;
			if (!success) {
				guard->handleFacebookApiError(FacebookLiveInfoOperation::UpdateLiveVideo, apiError);
				return;
			}

			if (const auto channel = guard->m_channel.lock())
				channel->updateSettings([currentData](auto &data) { data = currentData; });
			guard->m_lastFailedOperation = FacebookLiveInfoOperation::None;
			emit guard->liveInfoOperationFinished(true, {});
		});
		return;
	}

	channel->updateSettings([currentData](auto &data) { data = currentData; });
	m_lastFailedOperation = FacebookLiveInfoOperation::None;
	emit liveInfoOperationFinished(true, {});
}

void PLSLiveInfoFacebook::showSecondaryLoading()
{
	std::vector<PLSScheComboxItemData> loadingItems;
	PLSScheComboxItemData loading;
	loading.title = moduleText("facebook.liveinfo.permission.loading", "Loading Facebook pages...");
	loading.type = PLSScheComboxItemType::Ty_Loading;
	loading.itemHeight = SCHEDULE_ITEM_HEIGHT_40;
	loadingItems.push_back(loading);
	ui->shareSecondObject->showScheduleMenu(loadingItems);
}

void PLSLiveInfoFacebook::hideSecondaryLoading()
{
	ui->shareSecondObject->hideScheduleMenu();
}

void PLSLiveInfoFacebook::showPrimarySelectorMenu()
{
	if (IsLiving)
		return;

	const std::array<QPair<QString, QString>, 2> objectOptions = {QPair<QString, QString>{PublicObjectId, TimelineObjectFlags}, QPair<QString, QString>{PageObjectId, PageObjectFlags}};
	std::vector<PLSScheComboxItemData> items;
	items.reserve(objectOptions.size());
	for (const auto &[id, title] : objectOptions) {
		PLSScheComboxItemData item;
		item._id = id;
		item.title = title;
		item.isSelect = m_selectedFirstObjectId == id;
		item.itemHeight = SCHEDULE_ITEM_HEIGHT_40;
		items.push_back(item);
	}
	ui->shareFirstObject->showScheduleMenu(items);
}

void PLSLiveInfoFacebook::getMyPageListRequestAndCheckPermission(bool showLoading)
{
	if (showLoading)
		showSecondaryLoading();

	QStringList permissionList;
	permissionList << QString::fromUtf8(page_show_list_permission);
	permissionList << QString::fromUtf8(business_management_permission);
	const quint64 permissionGeneration = ++m_pagePermissionGeneration;
	QPointer<PLSLiveInfoFacebook> guard(this);
	m_platform->requestPermissionList(
		FacebookCommon::PLSAPICheckMyPageListPermission, permissionList, [guard, permissionGeneration, showLoading](bool granted, const FacebookCommon::RequestError &error) {
			if (!guard || permissionGeneration != guard->m_pagePermissionGeneration)
				return;

			if (!granted) {
				if (showLoading)
					guard->hideSecondaryLoading();
				guard->handleFacebookApiError(FacebookLiveInfoOperation::GetMyPageList, error);
				return;
			}

			PLSFaceBookRquest->getMyPageListRequest(guard->m_platform->accessToken(), [guard, permissionGeneration, showLoading](PLSAPIFacebook::PageListResult result,
																	     const QList<FacebookPageInfo> &pages,
																	     const FacebookCommon::RequestError &error) {
				if (!guard || permissionGeneration != guard->m_pagePermissionGeneration)
					return;

				if (result == PLSAPIFacebook::PageListResult::Failed || isFacebookTokenExpiredError(error)) {
					if (showLoading)
						guard->hideSecondaryLoading();
					guard->handleFacebookApiError(FacebookLiveInfoOperation::GetMyPageList, error);
					return;
				}
				guard->getMyPageListRequestSuccess(pages);
				if (result == PLSAPIFacebook::PageListResult::Complete) {
					guard->handleFacebookApiSuccess(FacebookLiveInfoOperation::GetMyPageList);
				} else {
					guard->m_lastFailedOperation = FacebookLiveInfoOperation::GetMyPageList;
					emit guard->liveInfoOperationFinished(
						false, moduleText("facebook.liveinfo.pages.partial.failed", "Some Facebook Pages couldn’t be loaded. Reopen the dropdown to try again."), false, false);
				}
				if (guard->ui->shareSecondObject->getMenuHide()) {
					return;
				}
				std::vector<PLSScheComboxItemData> items;
				for (const auto &page : pages) {
					PLSScheComboxItemData item;
					item._id = page.id;
					item.title = page.name;
					item.isSelect = page.id == guard->m_selectedSecondObjectId;
					item.itemHeight = SCHEDULE_ITEM_HEIGHT_40;
					items.push_back(item);
				}
				if (items.empty()) {
					PLSScheComboxItemData item;
					item.type = PLSScheComboxItemType::Ty_Placeholder;
					item.title = moduleText("facebook.empty.pagelist.tip", "No pages found.");
					item.itemHeight = SCHEDULE_ITEM_HEIGHT_40;
					items.push_back(item);
				}
				guard->ui->shareSecondObject->showScheduleMenu(items);
			});
		});
}

void PLSLiveInfoFacebook::getMyPageListRequestSuccess(const QList<FacebookPageInfo> &pages)
{
	if (IsTimelineObject)
		return;

	if (m_platform)
		m_platform->setPageTargets(pages);

	const QString pageName = m_platform ? m_platform->pageName(m_selectedSecondObjectId) : QString{};
	if (pageName.isEmpty()) {
		m_selectedSecondObjectId.clear();
		ui->shareSecondObject->setText(PAGE_COMBOX_DEFAULT_TEXT);
	} else {
		ui->shareSecondObject->setText(pageName);
	}
}

void PLSLiveInfoFacebook::showSecondarySelectorMenu()
{
	if (IsTimelineObject) {
		const std::array<QPair<QString, QString>, 3> privacyOptions = {QPair<QString, QString>{TimelinePublicId, TimelinePublicName},
									       QPair<QString, QString>{TimelineFriendsId, TimelineFriendsName},
									       QPair<QString, QString>{TimelineSelfId, TimelineSelfName}};
		std::vector<PLSScheComboxItemData> items;
		for (const auto &[id, title] : privacyOptions) {
			PLSScheComboxItemData item;
			item._id = id;
			item.title = title;
			item.isSelect = m_selectedSecondObjectId == id;
			item.itemHeight = SCHEDULE_ITEM_HEIGHT_40;
			items.push_back(item);
		}
		ui->shareSecondObject->showScheduleMenu(items);
		return;
	}

	if (IsPageObjectFlags) {
		getMyPageListRequestAndCheckPermission(true);
		return;
	}
}

FacebookLiveInfoData PLSLiveInfoFacebook::currentChannelData() const
{
	if (const auto channel = m_channel.lock())
		return channel->getLiveInfoData();
	return {};
}

void PLSLiveInfoFacebook::updateUI()
{
	const auto channel = m_channel.lock();
	if (!channel)
		return;
	const auto &data = channel->getLiveInfoData();
	m_selectedFirstObjectId = data.firstObjectId;
	m_selectedSecondObjectId = data.secondObjectId;
	ui->shareFirstObject->setupButton(data.getFirstObjectName());
	ui->shareSecondObject->setupButton(data.secondObjectName);
	ui->shareFirstObject->setButtonEnable(!IsLiving);
	ui->shareSecondObject->setButtonEnable(!(IsLiving && IsPageObjectFlags));
	ui->titleField->setText(data.title);
	ui->descriptionTitle->setPlainText(data.description);
}

} // namespace pls
