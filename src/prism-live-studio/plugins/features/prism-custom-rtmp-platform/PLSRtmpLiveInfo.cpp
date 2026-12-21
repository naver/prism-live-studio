/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSRtmpLiveInfo.h"
#include "CustomRtmpPlatform.h"
#include "CustomRtmpLocale.h"
#include "IChannelDashboard.h"
#include "PLSRtmpChannelView.h"
#include "ui_PLSRtmpLiveInfo.h"
#include <QPointer>
#include <QDialogButtonBox>
#include <libprism.h>
#include <utility>

PLSRtmpLiveInfo::PLSRtmpLiveInfo(std::shared_ptr<CustomRtmpPlatform> platform, pls::ILiveChannelPtr channel, const CustomRtmpChannelData &initialData, QWidget *parent)
	: PLSLiveInfo(parent), m_platform(std::move(platform)), m_channel(std::move(channel)), m_initialData(initialData), ui(new Ui::PLSRtmpLiveInfo)
{
	ui->setupUi(this);
	pls_use_css(this, {QStringLiteral("PLSRTMPChannelView")});
	if (auto *button = createOutputSettingGuideButton(ui->titleWidget, customRtmpTr("ResolutionGuide.MainTitle")))
		ui->titleLayout->addWidget(button);
	m_channelView = new PLSRtmpChannelView(CustomRtmpDialogMode::Edit, PLSRtmpChannelView::ViewOwner::LiveInfo, initialData, {}, this);
	ui->channelViewLayout->addWidget(m_channelView, 1);
	if (m_platform && m_channel) {
		m_channelView->setNameValidator(
			[platform = m_platform, channel = m_channel](const QString &name, QString *errorText) { return platform->isLiveInfoDisplayNameAvailable(name, channel->id(), errorText); });
	}
}

PLSRtmpLiveInfo::~PLSRtmpLiveInfo()
{
	if (m_platform)
		m_platform->clearPendingLiveInfoData();
	delete ui;
}

QIcon PLSRtmpLiveInfo::channelIcon(bool isError) const
{
	if (m_platform)
		return m_platform->channelIcon(isError);
	return {};
}

void PLSRtmpLiveInfo::showEvent(QShowEvent *event)
{
	PLSLiveInfo::showEvent(event);

	if (!m_platform || !m_channelView)
		return;
	m_channelView->syncOnlyPasteKeySetting();
}

void PLSRtmpLiveInfo::refreshLiveInfo()
{
	if (m_retrySave) {
		m_retrySave = false;
		saveLiveInfo(false);
		return;
	}
	emit liveInfoOperationFinished(true, {});
}

bool PLSRtmpLiveInfo::validateLiveInfo()
{
	if (!m_channelView)
		return false;

	const auto currentData = m_channelView->data();
	const bool streamKeyOptional = currentData.dataType == CustomRtmpChannelData::SRTType || currentData.dataType == CustomRtmpChannelData::RISTType;
	return !currentData.nickName.trimmed().isEmpty() && (streamKeyOptional || !currentData.streamKey.trimmed().isEmpty());
}

bool PLSRtmpLiveInfo::hasLiveInfoChanges() const
{
	return m_channelView && !CustomRtmpPlatform::knownViewFieldsEqual(m_initialData, m_channelView->data());
}

void PLSRtmpLiveInfo::saveLiveInfo(bool isPrepareLive)
{
	Q_UNUSED(isPrepareLive);
	if (!m_channelView || !m_platform || !m_channel || m_saveInProgress)
		return;

	syncPendingLiveInfoData();

	auto validation = m_channelView->validateSubmission();
	if (validation.success)
		validation = m_channelView->validateName();
	if (validation.success)
		validation = m_channelView->validateStreamKey();
	if (!validation.success) {
		m_retrySave = true;
		pls_alert_view(this, customRtmpTr("Alert.Title"), validation.errorMessage, {{QDialogButtonBox::Ok, customRtmpTr("OK")}}, QDialogButtonBox::Ok);
		pls_check_app_exiting();
		emit liveInfoSaveAlertHandled({validation.errorMessage});
		return;
	}

	const auto currentData = m_channelView->data();
	m_saveInProgress = true;
	const QPointer<PLSRtmpLiveInfo> guard(this);
	m_platform->updateCustomChannelData(m_channel->id(), currentData, {}, [guard, currentData](const CustomRtmpCheckResult &result) {
		if (!guard)
			return;
		guard->m_saveInProgress = false;
		guard->hideLoading();
		if (result.success) {
			guard->m_platform->clearPendingLiveInfoData();
			guard->m_initialData = currentData;
			guard->m_retrySave = false;
			const auto updatedChannel = guard->m_platform->getChannelById(guard->m_channel->id());
			guard->m_channel = updatedChannel;
			if (const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard)) {
				dashboard->storePlatformState(guard->m_platform->id(), guard->m_platform->save());
				dashboard->updateChannelUI(updatedChannel);
			}
		} else {
			guard->m_retrySave = true;
		}
		emit guard->liveInfoOperationFinished(result.success, result.errorMessage, result.isTokenExpired);
	});
}

void PLSRtmpLiveInfo::cancelPendingLiveInfoRequests()
{
	m_saveInProgress = false;
	m_retrySave = false;
	if (m_platform)
		m_platform->clearPendingLiveInfoData();
	hideLoading();
}

void PLSRtmpLiveInfo::syncPendingLiveInfoData()
{
	if (!m_platform || !m_channel || !m_channelView)
		return;

	const auto currentData = m_channelView->data();
	if (CustomRtmpPlatform::knownViewFieldsEqual(m_initialData, currentData))
		m_platform->clearPendingLiveInfoData();
	else
		m_platform->setPendingLiveInfoData(m_channel->id(), currentData);
}
