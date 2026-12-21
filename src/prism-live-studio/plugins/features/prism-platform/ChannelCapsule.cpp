/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "ChannelCapsule.h"
#include "ui_ChannelCapsule.h"

#include <QPixmap>
#include <QFontMetrics>
#include <QGridLayout>

#include "ChannelConfigPannel.h"
#include "ComplexHeaderIcon.h"
#include "PlatformCatalog.h"

#include <libprism.h>

namespace {
constexpr int kOneLineCardWidth = 180;
constexpr int kOneLineCardHeight = 52;
constexpr int kTwoLineCardHeight = 82;
}

ChannelCapsule::ChannelCapsule(QWidget *parent) : QFrame(parent), ui(std::make_unique<Ui::ChannelCapsule>())
{
	ui->setupUi(this);
	ui->UserIcon->setIconOnly(true);
	ui->UserIcon->setFixedSize(36, 36);
	ui->OutputDirection->setVisible(false);
	m_configPanel = new ChannelConfigPannel(this);
	ui->contentLayout->addWidget(m_configPanel, 0, 2);
	ui->contentLayout->setContentsMargins(8, 0, 8, 0);
	ui->contentLayout->setHorizontalSpacing(10);
	ui->contentLayout->setColumnStretch(1, 1);
	ui->contentLayout->setColumnMinimumWidth(0, 36);
	ui->HeaderPart->setFixedSize(36, 36);
	ui->verticalLayout->setContentsMargins(0, 0, 0, 0);
	ui->verticalLayout->setAlignment(ui->UserIcon, Qt::AlignVCenter);
	ui->InfoPart->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
	setMinimumWidth(0);
	setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
	ui->UserName->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
	ui->UserName->setMinimumWidth(0);
	ui->NickNameFrame->setMinimumWidth(0);
	ui->NickNameFrame->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
	ui->horizontalLayout_7->setStretch(0, 1);
	ui->InfoPart->setMinimumWidth(0);
	ui->ErrorLabel->setMinimumWidth(0);
	ui->ErrorLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	ui->CatogeryName->setMinimumWidth(0);
	ui->CatogeryName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	ui->verticalSpacer_2->changeSize(0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
	ui->verticalSpacer->changeSize(0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
	ui->verticalLayout_4->setAlignment(ui->TextFrame, Qt::AlignVCenter);
	ui->verticalLayout_2->setAlignment(ui->NickNameFrame, Qt::AlignVCenter);
	updateResponsiveLayout();

	connect(m_configPanel, &ChannelConfigPannel::activeChanged, this, &ChannelCapsule::activeChanged);
	connect(m_configPanel, &ChannelConfigPannel::directionChanged, this, &ChannelCapsule::directionChanged);
	connect(m_configPanel, &ChannelConfigPannel::disconnectRequested, this, &ChannelCapsule::disconnectRequested);
	connect(m_configPanel, &ChannelConfigPannel::showLiveInfoRequested, this, &ChannelCapsule::showLiveInfoRequested);
	connect(m_configPanel, &ChannelConfigPannel::shareRequested, this, &ChannelCapsule::shareRequested);
	connect(m_configPanel, &ChannelConfigPannel::controlLayoutChanged, this, [this]() {
		ui->contentLayout->invalidate();
		ui->contentLayout->activate();
		ui->horizontalLayout_7->activate();
		updateUserName();
	});
}

ChannelCapsule::~ChannelCapsule() = default;

void ChannelCapsule::resizeEvent(QResizeEvent *event)
{
	QFrame::resizeEvent(event);
	updateResponsiveLayout();
	ui->contentLayout->activate();
	ui->horizontalLayout_7->activate();
	updateUserName();
}

void ChannelCapsule::updateResponsiveLayout()
{
	const bool compact = width() <= kOneLineCardWidth;
	if (compact == m_compactLayout)
		return;

	m_compactLayout = compact;
	ui->contentLayout->removeWidget(m_configPanel);
	if (compact) {
		setFixedHeight(kTwoLineCardHeight);
		ui->contentLayout->setContentsMargins(8, 10, 8, 8);
		ui->contentLayout->setVerticalSpacing(6);
		ui->HeaderPart->setFixedHeight(36);
		ui->verticalLayout->setContentsMargins(0, 0, 0, 0);
		ui->verticalLayout_4->setContentsMargins(0, 0, 0, 0);
		ui->contentLayout->addWidget(m_configPanel, 1, 0, 1, 2);
		ui->contentLayout->setRowMinimumHeight(0, 0);
		ui->contentLayout->setRowStretch(0, 0);
		ui->contentLayout->setRowStretch(1, 1);
		ui->contentLayout->setAlignment(ui->HeaderPart, Qt::AlignVCenter);
		ui->contentLayout->setAlignment(ui->InfoPart, Qt::AlignVCenter);
		ui->contentLayout->setAlignment(m_configPanel, Qt::AlignVCenter);
	} else {
		setFixedHeight(kOneLineCardHeight);
		ui->contentLayout->setContentsMargins(8, 0, 8, 0);
		ui->contentLayout->setVerticalSpacing(0);
		ui->HeaderPart->setFixedHeight(36);
		ui->verticalLayout->setContentsMargins(0, 0, 0, 0);
		ui->verticalLayout_4->setContentsMargins(0, 0, 0, 0);
		ui->contentLayout->addWidget(m_configPanel, 0, 2);
		ui->contentLayout->setRowMinimumHeight(0, 0);
		ui->contentLayout->setRowStretch(0, 0);
		ui->contentLayout->setRowStretch(1, 0);
		ui->contentLayout->setAlignment(ui->HeaderPart, Qt::AlignVCenter);
		ui->contentLayout->setAlignment(ui->InfoPart, Qt::AlignVCenter);
		ui->contentLayout->setAlignment(m_configPanel, Qt::AlignVCenter);
	}
	m_configPanel->setCompactLayout(compact);
	ui->contentLayout->invalidate();
	ui->contentLayout->activate();
	updateUserName();
	updateGeometry();
}

void ChannelCapsule::updateUserName()
{
	if (!m_channel)
		return;
	const QFontMetrics metrics(ui->UserName->font());
	const QString ellipsis(QChar(0x2026));
	ui->UserName->setMinimumWidth(metrics.horizontalAdvance(ellipsis));
	const QString elided = metrics.elidedText(m_channel->name(), Qt::ElideRight, qMax(0, ui->NickNameFrame->contentsRect().width()));
	ui->UserName->setText(elided.isEmpty() ? ellipsis : elided);
}

void ChannelCapsule::setChannel(const pls::ILiveChannelPtr &channel, bool visible, bool active, bool live, bool liveSessionMember, bool liveEnabled, bool canStopLive, bool loading,
				pls::dashboard::LiveState liveState)
{
	m_channel = channel;
	m_visible = visible;
	m_active = active;
	m_live = live;
	m_liveSessionMember = liveSessionMember;
	m_liveEnabled = liveEnabled;
	m_canStopLive = canStopLive;
	m_loading = loading;
	m_liveState = liveState;
	updateDisplay();
}

QString ChannelCapsule::uuid() const
{
	return m_channel ? m_channel->uuid() : QString();
}

void ChannelCapsule::updateDisplay()
{
	if (!m_channel) {
		setVisible(false);
		return;
	}

	setVisible(m_live ? true : m_visible);
	const bool enabled = (m_live ? (m_liveSessionMember && m_liveEnabled) : m_active) && !m_loading;
	ui->HeaderPart->setEnabled(enabled);
	ui->InfoPart->setEnabled(enabled);
	m_configPanel->setEnabled(!m_live || enabled);
	updatePlatformBadge();

	updateUserName();
	ui->CatogeryFrame->setVisible(false);

	const QString error = m_channel->errorString();
	ui->ErrorLabel->setText(error);
	ui->ErrorFrame->setVisible(!error.isEmpty());
	ui->TextFrame->setVisible(error.isEmpty());

	m_configPanel->setChannel(m_channel, m_active, m_live, m_liveEnabled, m_canStopLive, m_loading);
	updateResponsiveLayout();
}

void ChannelCapsule::updatePlatformBadge()
{
	const auto platform = m_channel->platform();
	const auto badge = PlatformCatalog::instance().channelBadge(m_channel, QSize(30, 30) * 4);
	ui->UserIcon->setPixmaps(QPixmap{}, badge, platform ? pls_platform_id_name(platform->id()) : QString{});
	ui->UserIcon->setLoading(m_liveState == pls::dashboard::LiveState::Loading);
	ComplexHeaderIcon::Status status = ComplexHeaderIcon::Status::Closed;
	if ((m_live || m_liveSessionMember) && (m_liveState == pls::dashboard::LiveState::EndedByPlatform || m_liveState == pls::dashboard::LiveState::StopByClick || !m_liveEnabled)) {
		status = ComplexHeaderIcon::Status::UnexpectedEnded;
	} else if (m_live && m_active && m_liveSessionMember && m_liveEnabled) {
		status = ComplexHeaderIcon::Status::Live;
	} else if (!m_live && m_active) {
		status = ComplexHeaderIcon::Status::Open;
	}
	ui->UserIcon->setStatus(status);
}
