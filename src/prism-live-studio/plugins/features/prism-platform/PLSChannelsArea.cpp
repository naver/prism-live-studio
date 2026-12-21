/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include <FrontendStreamingState.h>
#include "PLSChannelsArea.h"
#include "ui_ChannelsArea.h"

#include <algorithm>
#include <utility>

#include <QAction>
#include <QFontMetrics>
#include <QLabel>
#include <QMenu>
#include <QPaintEvent>
#include <QPainter>
#include <QPushButton>
#include <QSet>
#include <QShowEvent>
#include <QStringList>
#include <QThread>

#include <IOBSThemeAPI.h>
#include <EventBus.h>
#include <liblog.h>
#include <libprism.h>
#include <libutils-api.h>

#include "ChannelCapsule.h"
#include "ChannelDashboard.h"
#include "ChannelsEmptyStatePanel.h"
#include "ChannelsLoadingOverlay.h"
#include "PLSChannelShareDialog.h"
#include "PlatformCatalog.h"
#include "PlatformLocale.h"

namespace {
constexpr int kBadgeHeight = 14;          // 设计稿：Added 徽标高度
constexpr qreal kBadgeRightInset = 19.91; // 设计稿：徽标右缘到菜单右边界的间距
constexpr qreal kBadgeTextLeftInset = 6.0;
constexpr qreal kBadgeTextRightInset = 4.0;

QColor themeColor(const QString &variable, const QColor &fallback)
{
	if (auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme) {
		const QColor color = theme->color(variable);
		if (color.isValid())
			return color;
	}
	return fallback;
}

class ChannelsAddMenu final : public QMenu {
public:
	using QMenu::QMenu;

	void paintEvent(QPaintEvent *event) override
	{
		QMenu::paintEvent(event);

		QPainter painter(this);
		painter.setRenderHint(QPainter::Antialiasing);
		QFont badgeFont;
		badgeFont.setWeight(QFont::Normal);
		badgeFont.setPixelSize(10);
		painter.setFont(badgeFont);
		const QFontMetricsF badgeFontMetrics(badgeFont);
		const QColor badgeBackground = themeColor(QStringLiteral("--highlight_color"), QColor(0xef, 0xfc, 0x35));
		const bool isPrismTheme = [&]() {
			if (auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme)
				return theme->isPrism();
			return false;
		}();
		const QColor badgeTextColor = isPrismTheme ? QColor(Qt::black) : QColor(Qt::white);
		for (QAction *action : actions()) {
			if (!action->property("channelAdded").toBool())
				continue;

			const QRect actionRect = actionGeometry(action);
			const QString badgeText = action->property("channelAddedText").toString();
			const qreal textWidth = badgeFontMetrics.horizontalAdvance(badgeText);
			const qreal badgeWidth = textWidth + kBadgeTextLeftInset + kBadgeTextRightInset;
			const qreal badgeX = width() - 1.0 - kBadgeRightInset - badgeWidth;
			const QRectF badgeRect(badgeX, actionRect.center().y() - kBadgeHeight / 2.0, badgeWidth, kBadgeHeight);
			painter.save();
			painter.setBrush(badgeBackground);
			painter.setPen(Qt::NoPen);
			painter.drawRoundedRect(badgeRect, 8, 8);
			painter.setPen(badgeTextColor);
			const QRectF badgeTextBounds = badgeFontMetrics.tightBoundingRect(badgeText);
			const qreal badgeTextBaseline = badgeRect.center().y() - (badgeTextBounds.top() + badgeTextBounds.bottom()) / 2.0;
			painter.drawText(QPointF(badgeRect.left() + kBadgeTextLeftInset, badgeTextBaseline), badgeText);
			painter.restore();
		}
	}
};
} // namespace

PLSChannelsArea::PLSChannelsArea(QWidget *parent) : QFrame(parent), ui(std::make_unique<Ui::ChannelsArea>())
{
	ui->setupUi(this);
	setMinimumSize(0, 0);
	setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
	ui->CapusuleLayout->addStretch(1);
	pls_use_css(this, QStringList{QStringLiteral("PLSChannelsArea")});
	ui->ContentStack->setMinimumSize(0, 0);
	ui->ContentStack->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
	ui->ChannelsPage->setMinimumWidth(0);
	ui->ChannelsPage->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
	ui->ChannelScrollArea->setMinimumWidth(0);
	ui->ChannelScrollArea->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
	ui->scrollAreaWidgetContents->setMinimumWidth(0);
	ui->scrollAreaWidgetContents->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Minimum);

	createHeader();

	m_loadingOverlay = new ChannelsLoadingOverlay(this);

	m_emptyPanel = new ChannelsEmptyStatePanel(ui->ContentStack);
	ui->ContentStack->insertWidget(1, m_emptyPanel);
	connect(m_emptyPanel, &ChannelsEmptyStatePanel::loginRequested, this, &PLSChannelsArea::loginRequested);
	connect(m_emptyPanel, &ChannelsEmptyStatePanel::customRtmpRequested, this, &PLSChannelsArea::customRtmpRequested);
	ui->ContentStack->setCurrentIndex(1);
}

PLSChannelsArea::~PLSChannelsArea() = default;

void PLSChannelsArea::showEvent(QShowEvent *event)
{
	// The initial empty page is only a shell until channel data has been restored.
	if (!m_firstLoadPending && m_channels.isEmpty())
		m_emptyPanel->ensureUiBuilt();
	QFrame::showEvent(event);
}

void PLSChannelsArea::setPlatforms(const pls::ILivePlatforms &platforms)
{
	m_platforms = platforms;
	m_emptyPanel->setPlatforms(platforms);
}

void PLSChannelsArea::setChannels(const pls::ILiveChannels &channels, const ChannelStates &states, bool live)
{
	Q_ASSERT(QThread::currentThread() == thread());
	QStringList previousUuids;
	previousUuids.reserve(m_channels.size());
	for (const auto &channel : std::as_const(m_channels)) {
		if (channel)
			previousUuids.append(channel->uuid());
	}

	pls::ILiveChannels nextChannels;
	nextChannels.reserve(channels.size());
	QStringList nextUuids;
	nextUuids.reserve(channels.size());
	QSet<QString> fresh;
	for (const auto &channel : channels) {
		if (!channel || fresh.contains(channel->uuid()))
			continue;
		fresh.insert(channel->uuid());
		nextChannels.append(channel);
		nextUuids.append(channel->uuid());
	}
	const bool topologyChanged = previousUuids != nextUuids;

	QHash<QString, ChannelState> statesByUuid;
	for (const auto &state : states) {
		if (!statesByUuid.contains(state.uuid))
			statesByUuid.insert(state.uuid, state);
	}
	m_channels = std::move(nextChannels);
	m_live = live;
	m_visibleStates.clear();
	m_activeStates.clear();
	m_liveSessionMembers.clear();
	m_liveEnabledStates.clear();
	m_liveStates.clear();
	for (const auto &channel : std::as_const(m_channels)) {
		const auto state = statesByUuid.constFind(channel->uuid());
		Q_ASSERT_X(state != statesByUuid.cend(), "PLSChannelsArea::setChannels", "Missing channel state");
		if (state != statesByUuid.cend())
			applyChannelState(state.value());
		else
			applyChannelState({channel->uuid()});
	}

	if (topologyChanged) {
		for (auto it = m_capsules.begin(); it != m_capsules.end();) {
			if (fresh.contains(it.key())) {
				++it;
				continue;
			}
			ui->CapusuleLayout->removeWidget(it.value());
			delete it.value();
			it = m_capsules.erase(it);
		}
		for (auto *capsule : std::as_const(m_capsules))
			ui->CapusuleLayout->removeWidget(capsule);
	}

	const int liveEnabledCount = liveEnabledChannelCount();
	for (const auto &channel : std::as_const(m_channels)) {
		const QString uuid = channel->uuid();
		auto *capsule = m_capsules.value(uuid, nullptr);
		if (!capsule) {
			capsule = new ChannelCapsule(ui->CapsulesFrame);
			m_capsules.insert(uuid, capsule);
			connect(capsule, &ChannelCapsule::activeChanged, this, &PLSChannelsArea::activeChanged);
			connect(capsule, &ChannelCapsule::directionChanged, this, &PLSChannelsArea::directionChanged);
			connect(capsule, &ChannelCapsule::disconnectRequested, this, &PLSChannelsArea::disconnectRequested);
			connect(capsule, &ChannelCapsule::showLiveInfoRequested, this, &PLSChannelsArea::showLiveInfoRequested);
			connect(capsule, &ChannelCapsule::shareRequested, this, &PLSChannelsArea::showShareDialog);
		}
		updateCapsule(capsule, channel, liveEnabledCount);
		if (topologyChanged)
			ui->CapusuleLayout->insertWidget(qMax(0, ui->CapusuleLayout->count() - 1), capsule);
	}

	const bool firstLoadPending = m_firstLoadPending;
	m_firstLoadPending = false;
	updateInteractionEnabled();
	if (firstLoadPending)
		updateLoadingOverlayVisibility();
	if (m_channels.isEmpty() && isVisible())
		m_emptyPanel->ensureUiBuilt();
	ui->ContentStack->setCurrentIndex(m_channels.isEmpty() ? 1 : 0);
}

void PLSChannelsArea::updateChannelStates(const ChannelStates &states)
{
	Q_ASSERT(QThread::currentThread() == thread());
	QSet<QString> targets;
	bool availabilityChanged = false;
	for (const auto &state : states) {
		if (!m_capsules.contains(state.uuid) || targets.contains(state.uuid))
			continue;
		availabilityChanged |= m_liveSessionMembers.value(state.uuid, false) != state.liveSessionMember || m_liveEnabledStates.value(state.uuid, true) != state.liveEnabled;
		applyChannelState(state);
		targets.insert(state.uuid);
	}
	if (targets.isEmpty())
		return;
	if (availabilityChanged)
		refreshAllCapsules();
	else
		refreshCapsules(targets);
}

void PLSChannelsArea::updateChannelUI(const pls::ILiveChannelPtr &channel)
{
	if (!channel)
		return;

	const QString uuid = channel->uuid();
	const auto it = std::find_if(m_channels.begin(), m_channels.end(), [&uuid](const auto &current) { return current && current->uuid() == uuid; });
	if (it == m_channels.end())
		return;

	*it = channel;
	if (auto *capsule = m_capsules.value(uuid, nullptr))
		updateCapsule(capsule, channel, liveEnabledChannelCount());
}

void PLSChannelsArea::setChannelState(const QString &uuid, bool visible, bool active)
{
	m_visibleStates.insert(uuid, true);
	m_activeStates.insert(uuid, active);
	refreshCapsules({uuid});
}

void PLSChannelsArea::setLiveChannelAvailability(const QString &uuid, bool sessionMember, bool enabled)
{
	const bool stateChanged = m_liveSessionMembers.value(uuid, false) != sessionMember || m_liveEnabledStates.value(uuid, true) != enabled;
	m_liveSessionMembers.insert(uuid, sessionMember);
	m_liveEnabledStates.insert(uuid, enabled);
	if (stateChanged) {
		refreshAllCapsules();
		return;
	}

	refreshCapsules({uuid});
}

void PLSChannelsArea::setLiveChannelState(const QString &uuid, pls::dashboard::LiveState state)
{
	if (m_liveStates.value(uuid, pls::dashboard::LiveState::Live) == state)
		return;
	m_liveStates.insert(uuid, state);
	refreshCapsules({uuid});
}

void PLSChannelsArea::setLoading(bool loading)
{
	m_loading = loading;
	updateInteractionEnabled();
	updateLoadingOverlayVisibility();
	refreshAllCapsules();
}

void PLSChannelsArea::setInteractionBlocked(bool blocked)
{
	m_interactionBlocked = blocked;
	updateInteractionEnabled();
}

void PLSChannelsArea::setLiveState(bool live)
{
	m_live = live;
	refreshAllCapsules();
	updateInteractionEnabled();
}

void PLSChannelsArea::refreshSessionPhase()
{
	if (pls::frontendStreamingBusy()) {
		if (m_addChannelMenu)
			m_addChannelMenu->close();
	}
	updateInteractionEnabled();
}

void PLSChannelsArea::createHeader()
{
	auto *titleLabel = new QLabel(platformTr("Channels.MyChannel"), ui->HeaderFrame);
	titleLabel->setObjectName(QStringLiteral("MyChannelsTitleLabel"));
	titleLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
	titleLabel->setMinimumWidth(0);
	titleLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	auto *addButton = new QPushButton(ui->HeaderFrame);
	addButton->setObjectName(QStringLiteral("AddChannelIconButton"));
	addButton->setToolTip(platformTr("Channels.addwin.Channels"));
	addButton->setAccessibleName(platformTr("Channels.addwin.Channels"));
	m_addChannelButton = addButton;
	ui->HeaderLayout->addWidget(titleLabel, 1);
	ui->HeaderLayout->addWidget(addButton);
	ui->HeaderLayout->setAlignment(titleLabel, Qt::AlignVCenter);
	ui->HeaderLayout->setAlignment(addButton, Qt::AlignVCenter);
	connect(addButton, &QPushButton::clicked, this, &PLSChannelsArea::showAddDialog);
	updateInteractionEnabled();
}

void PLSChannelsArea::showAddDialog()
{
	pls_check_app_exiting();
	if (pls::frontendStreamingBusy())
		return;
	if (!m_channels.isEmpty()) {
		showAddChannelMenu();
		return;
	}
	// The empty-state panel already exposes the platform cards and the Custom RTMP add button.
}

void PLSChannelsArea::showAddChannelMenu()
{
	if (!m_addChannelButton)
		return;

	auto *menu = new ChannelsAddMenu(this);
	menu->setAttribute(Qt::WA_DeleteOnClose);
	menu->setObjectName(QStringLiteral("AddChannelMenu"));
	// QMenu is a top-level window, so PLSChannelsArea's cascaded stylesheet doesn't
	// reliably reach it; load only the dedicated popup stylesheet.
	pls_use_css(menu, QStringLiteral("PLSChannelsAreaMenu"));
	m_addChannelMenu = menu;

	auto &catalog = PlatformCatalog::instance();
	const auto entries = catalog.resolveEntries(m_platforms);
	for (const auto &entry : entries) {
		const bool isCustomRtmp = entry.platform && entry.platform->id() == pls::PlatformId::CustomRtmp;
		auto *action = menu->addAction(entry.name);
		action->setObjectName(isCustomRtmp ? QStringLiteral("customRtmpAction") : QStringLiteral("channelAddAction"));
		action->setEnabled(!entry.connected);
		if (entry.connected) {
			action->setProperty("channelAdded", true);
			action->setProperty("channelAddedText", platformTr("Channels.AddChannelMenu.Added"));
		}
		connect(action, &QAction::triggered, this, [this, entry]() {
			if (pls_is_app_exiting())
				return;
			if (entry.platform && entry.platform->id() == pls::PlatformId::CustomRtmp)
				emit customRtmpRequested(entry.raw);
			else if (entry.platform)
				emit loginRequested(entry.platform);
		});
	}

	menu->exec(m_addChannelButton->mapToGlobal(QPoint(0, m_addChannelButton->height())));
	pls_check_app_exiting();
	m_addChannelMenu.clear();
}

void PLSChannelsArea::showShareDialog(const pls::ILiveChannelPtr &channel)
{
	pls_check_app_exiting();
	if (!channel) {
		PLS_ERROR("PLSChannelsArea", "cannot show share dialog without a channel");
		return;
	}

	const QString serviceLiveLink = channel->getServiceLiveLink();
	const QString shareUrl = serviceLiveLink.isEmpty() ? channel->sharedUrl() : serviceLiveLink;
	if (shareUrl.trimmed().isEmpty()) {
		PLS_ERROR("PLSChannelsArea", "cannot show share dialog without a channel URL");
		if (const auto dashboard = queryChannelDashboard())
			dashboard->showSimpleError(this, platformTr("Channels.EmptyShareUrl").arg(ChannelDashboard::platformDisplayName(channel)));
		return;
	}
	if (m_shareDialog)
		m_shareDialog->close();

	auto *dialog = new PLSChannelShareDialog(channel->name(), shareUrl, this);
	m_shareDialog = dialog;
	dialog->show();
	dialog->raise();
	dialog->activateWindow();
}

void PLSChannelsArea::closeChannelPopups()
{
	if (m_addChannelMenu)
		m_addChannelMenu->close();
	if (m_shareDialog)
		m_shareDialog->close();
	m_shareDialog.clear();
}

void PLSChannelsArea::clearRuntime()
{
	closeChannelPopups();
	m_loading = false;
	m_live = false;
	updateInteractionEnabled();
	updateLoadingOverlayVisibility();
	for (auto *capsule : m_capsules) {
		ui->CapusuleLayout->removeWidget(capsule);
		delete capsule;
	}
	m_capsules.clear();
	m_channels.clear();
	m_platforms.clear();
	m_visibleStates.clear();
	m_activeStates.clear();
	m_liveSessionMembers.clear();
	m_liveEnabledStates.clear();
	m_liveStates.clear();
}

void PLSChannelsArea::updateInteractionEnabled()
{
	const bool baseEnabled = !m_loading && !m_interactionBlocked && !m_firstLoadPending;
	setEnabled(baseEnabled);

	const bool canClickHeaderButtons = baseEnabled && !pls::frontendStreamingBusy();
	if (m_addChannelButton) {
		m_addChannelButton->setEnabled(canClickHeaderButtons);
		pls_flush_style(m_addChannelButton);
		m_addChannelButton->update();
	}
}

void PLSChannelsArea::updateLoadingOverlayVisibility()
{
	if (m_loadingOverlay)
		m_loadingOverlay->setVisible(m_firstLoadPending || m_loading);
}

void PLSChannelsArea::applyChannelState(const ChannelState &state)
{
	// Preserve setChannelState's existing visibility policy.
	m_visibleStates.insert(state.uuid, true);
	m_activeStates.insert(state.uuid, state.active);
	m_liveSessionMembers.insert(state.uuid, state.liveSessionMember);
	m_liveEnabledStates.insert(state.uuid, state.liveEnabled);
	m_liveStates.insert(state.uuid, state.liveState);
}

int PLSChannelsArea::liveEnabledChannelCount() const
{
	int liveEnabledCount = 0;
	for (const auto &item : m_channels) {
		if (!item)
			continue;
		const QString itemUuid = item->uuid();
		if (m_liveSessionMembers.value(itemUuid, false) && m_liveEnabledStates.value(itemUuid, true))
			++liveEnabledCount;
	}
	return liveEnabledCount;
}

void PLSChannelsArea::refreshAllCapsules()
{
	const int liveEnabledCount = liveEnabledChannelCount();
	for (const auto &channel : std::as_const(m_channels)) {
		if (channel) {
			if (auto *capsule = m_capsules.value(channel->uuid(), nullptr))
				updateCapsule(capsule, channel, liveEnabledCount);
		}
	}
}

void PLSChannelsArea::refreshCapsules(const QSet<QString> &uuids)
{
	if (uuids.isEmpty())
		return;
	const int liveEnabledCount = liveEnabledChannelCount();
	for (const auto &channel : std::as_const(m_channels)) {
		if (!channel || !uuids.contains(channel->uuid()))
			continue;
		if (auto *capsule = m_capsules.value(channel->uuid(), nullptr))
			updateCapsule(capsule, channel, liveEnabledCount);
	}
}

void PLSChannelsArea::updateCapsule(ChannelCapsule *capsule, const pls::ILiveChannelPtr &channel, int liveEnabledCount)
{
	const QString uuid = channel->uuid();
	const bool liveSessionMember = m_liveSessionMembers.value(uuid, false);
	const bool liveEnabled = m_liveEnabledStates.value(uuid, true);
	const auto liveState = m_liveStates.value(uuid, pls::dashboard::LiveState::Live);
	const bool canStopLive = m_live && liveSessionMember && liveEnabled && liveEnabledCount > 1;
	capsule->setChannel(channel, m_visibleStates.value(uuid, true), m_activeStates.value(uuid, false), m_live, liveSessionMember, liveEnabled, canStopLive, m_loading, liveState);
}
