/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "ChannelConfigPannel.h"
#include "ui_ChannelConfigPannel.h"
#include "ChannelDashboard.h"

#include <QAction>
#include <QApplication>
#include <QIcon>
#include <QMenu>
#include <QMouseEvent>
#include <QProxyStyle>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSizePolicy>

#include <array>
#include <utility>

#include <libprism.h>
#include <libutils-api.h>
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/bmem.h>

#include <IChannelDashboard.h>
#include <InstanceManager.h>

#include "PlatformLocale.h"

namespace {
enum class DualOutputIconState { Normal, Disabled };

bool isAnyOutputActive()
{
	return obs_frontend_streaming_active() || obs_frontend_recording_active() || obs_frontend_replay_buffer_active() || obs_frontend_virtualcam_active();
}

QString dualOutputIconResource(pls::DualOutput direction, DualOutputIconState state)
{
	static const std::array<QString, 2> directionNames = {
		QStringLiteral("horizontal"),
		QStringLiteral("vertical"),
	};
	static const std::array<QString, 2> stateNames = {
		QStringLiteral("normal"),
		QStringLiteral("disabled"),
	};
	const int directionIndex = direction == pls::Vertical ? 1 : 0;
	return QStringLiteral("resources/images/%1/dualoutput/dualoutput_%2_%3.svg").arg(pls_theme_resource_dir(), directionNames[directionIndex], stateNames[static_cast<int>(state)]);
}

QIcon dualOutputIcon(pls::DualOutput direction, DualOutputIconState state)
{
	const QByteArray relativePath = dualOutputIconResource(direction, state).toUtf8();
	char *path = obs_module_file(relativePath.constData());
	if (!path)
		return {};
	const QIcon icon(QString::fromUtf8(path));
	bfree(path);
	return icon;
}

std::pair<QIcon, QString> dualOutputActionData(pls::DualOutput direction, DualOutputIconState state = DualOutputIconState::Normal)
{
	static const std::array<QString, 2> directionNames = {
		QStringLiteral("horizontal"),
		QStringLiteral("vertical"),
	};
	const int directionIndex = direction == pls::Vertical ? 1 : 0;
	return {dualOutputIcon(direction, state), platformTr(QStringLiteral("Channels.dualoutput.%1").arg(directionNames[directionIndex]))};
}

class DualOutputMenuStyle final : public QProxyStyle {
public:
	int pixelMetric(PixelMetric metric, const QStyleOption *option, const QWidget *widget) const override
	{
		if (metric == PM_SmallIconSize)
			return 28;
		return QProxyStyle::pixelMetric(metric, option, widget);
	}
};
}

ChannelConfigPannel::ChannelConfigPannel(QWidget *parent) : QFrame(parent), ui(std::make_unique<Ui::ChannelConfigPannel>())
{
	ui->setupUi(this);
	ui->EnableSwitch->setCheckable(true);
	updateEnableSwitchToolTip();
	ui->ConfigBtn->setToolTip(platformTr(QStringLiteral("Channels.MoreTip")));
	ui->ConfigBtn->setAccessibleName(ui->ConfigBtn->toolTip());
	ui->horizontalSpacer->changeSize(4, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
	ui->horizontalSpacer_2->changeSize(4, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
	ui->horizontalSpacer_3->changeSize(4, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
	ui->horizontalSpacer_7->changeSize(0, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
	ui->horizontalLayout->setAlignment(ui->EnableSwitch, Qt::AlignVCenter);
	ui->horizontalLayout->setAlignment(ui->dualOutputBtn, Qt::AlignVCenter);
	ui->horizontalLayout->setAlignment(ui->ConfigBtn, Qt::AlignVCenter);
	ui->horizontalLayout->invalidate();
	ui->dualOutputBtn->setAttribute(Qt::WA_Hover, true);
	ui->dualOutputBtn->setMouseTracking(true);
	ui->dualOutputIconLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
	ui->arrowIconLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
	connect(ui->dualOutputBtn, &QPushButton::clicked, this, &ChannelConfigPannel::showDualOutputMenu);
	ui->dualOutputBtn->installEventFilter(this);
	qApp->installEventFilter(this);

	connect(ui->EnableSwitch, &QPushButton::toggled, this, [this](bool checked) {
		PLS_INFO("ChannelDashboard", "ChannelConfigPannel EnableSwitch checked=%s", pls_bool_2_string(checked));
		if (m_bDualoutputMenuShow) {
			cancelDualOutputMenu();
			return;
		}

		const auto dashboard = queryChannelDashboard();
		if (!m_channel || !dashboard)
			return;
		emit activeChanged(m_channel->uuid(), checked);
	});
	connect(ui->ConfigBtn, &QPushButton::clicked, this, &ChannelConfigPannel::showMenu);
}

ChannelConfigPannel::~ChannelConfigPannel() = default;

void ChannelConfigPannel::setCompactLayout(bool compact)
{
	if (m_compactLayout == compact)
		return;

	m_compactLayout = compact;
	ui->horizontalSpacer->changeSize(compact ? 0 : 4, 0, QSizePolicy::Fixed, QSizePolicy::Fixed);
	ui->horizontalLayout->setContentsMargins(0, 0, 0, 0);
	ui->horizontalSpacer_2->changeSize(compact ? 0 : 4, 0, compact ? QSizePolicy::Expanding : QSizePolicy::Fixed, QSizePolicy::Fixed);
	ui->horizontalSpacer_3->changeSize(compact ? 0 : 4, 0, compact ? QSizePolicy::Expanding : QSizePolicy::Fixed, QSizePolicy::Fixed);
	ui->horizontalLayout->invalidate();
	updateGeometry();
}

void ChannelConfigPannel::setChannel(const pls::ILiveChannelPtr &channel, bool active, bool live, bool liveEnabled, bool canStopLive, bool loading)
{
	m_channel = channel;
	m_active = active;
	m_live = live;
	m_loading = loading;
	QSignalBlocker blocker(ui->EnableSwitch);
	ui->EnableSwitch->setChecked(active);
	updateEnableSwitchToolTip();
	const bool hasChannel = static_cast<bool>(m_channel);
	ui->EnableSwitch->setEnabled(hasChannel && !loading && (!live || (liveEnabled && canStopLive)));
	const auto platform = m_channel ? m_channel->platform() : nullptr;
	const bool isCustomRtmp = m_channel && m_channel->isCustomRtmp();
	const bool isBand = platform && platform->id() == pls::PlatformId::Band;
	ui->ConfigBtn->setEnabled(hasChannel && !loading);
	updateDualOutputUi();
}

void ChannelConfigPannel::updateDualOutputUi()
{
	const auto dashboard = queryChannelDashboard();
	const bool visible = dashboard && dashboard->isDualOutputEnabled() && static_cast<bool>(m_channel);
	const bool visibilityChanged = ui->dualOutputBtn->isVisible() != visible;
	const bool outputActive = isAnyOutputActive();
	ui->dualOutputBtn->setVisible(visible);
	ui->dualOutputBtn->setEnabled(visible && !outputActive && !m_loading && ui->EnableSwitch->isEnabled());
	ui->dualOutputBtn->setToolTip(outputActive ? platformTr(QStringLiteral("Channels.OutputDirectionDisabledTip")) : QString());
	if (!visible) {
		ui->horizontalLayout->invalidate();
		updateGeometry();
		if (visibilityChanged)
			emit controlLayoutChanged();
		return;
	}
	updateDualOutputUi(dashboard->getDualOutput(m_channel->uuid()));
	ui->horizontalLayout->invalidate();
	updateGeometry();
	if (visibilityChanged)
		emit controlLayoutChanged();
}

void ChannelConfigPannel::updateDualOutputUi(pls::DualOutput direction)
{
	const QString orientation = direction == pls::Vertical ? QStringLiteral("V") : QStringLiteral("H");
	const QString state = ui->dualOutputBtn->isEnabled() ? QStringLiteral("normal") : QStringLiteral("disabled");
	pls_flush_style(ui->dualOutputIconLabel, "orientation", orientation);
	pls_flush_style(ui->dualOutputIconLabel, "state", state);
	pls_flush_style(ui->arrowIconLabel, "state", state);
}

void ChannelConfigPannel::showDualOutputMenu()
{
	if (!m_channel)
		return;
	const auto channelUuid = m_channel->uuid();
	const auto dashboard = queryChannelDashboard();
	if (!dashboard || !dashboard->isDualOutputEnabled())
		return;
	if (isAnyOutputActive())
		return;
	if (m_bDualoutputMenuShow) {
		cancelDualOutputMenu();
		return;
	}
	const bool exclusive = dashboard->isExclusiveChannel(m_channel);
	const auto current = dashboard->getDualOutput(m_channel->uuid());
	const QList<pls::DualOutput> directions = {pls::Horizontal, pls::Vertical};

	Q_ASSERT(!m_dualMenu);
	m_dualMenu = std::make_unique<QMenu>();
	m_dualMenu->setObjectName(QStringLiteral("dualMenu"));
	m_dualMenu->setWindowFlags(Qt::Popup | Qt::NoDropShadowWindowHint);
	m_dualMenu->setStyle(new DualOutputMenuStyle);
	pls_use_css(m_dualMenu.get(), QStringLiteral("ChannelMenus"));

	for (const auto direction : directions) {
		const bool enabled = !exclusive;
		const auto actionData = dualOutputActionData(direction, enabled ? DualOutputIconState::Normal : DualOutputIconState::Disabled);
		auto *action = m_dualMenu->addAction(actionData.first, actionData.second);
		action->setCheckable(true);
		action->setData(static_cast<int>(direction));
		connect(action, &QAction::triggered, this, [this, channelUuid, direction]() {
			if (!m_channel || m_channel->uuid() != channelUuid)
				return;
			const auto dashboard = queryChannelDashboard();
			if (!dashboard)
				return;
			if (direction != dashboard->getDualOutput(channelUuid)) {
				emit directionChanged(channelUuid, direction);
			}
		});

		const bool selected = current == direction;
		action->setChecked(selected);
		action->setEnabled(enabled);
	}
	const int menuWidth = qMax(210, m_dualMenu->sizeHint().width());
	m_dualMenu->setFixedWidth(menuWidth);
	const QPoint menuPosition = ui->dualOutputBtn->mapToGlobal(QPoint(0, ui->dualOutputBtn->height()));
	pls_flush_style(ui->dualOutputIconLabel, "state", QStringLiteral("pressed"));
	pls_flush_style(ui->arrowIconLabel, "state", QStringLiteral("pressed"));
	m_bDualoutputMenuShow = true;
	QPointer<ChannelConfigPannel> panelGuard(this);
	m_dualMenu->exec(menuPosition);
	if (!panelGuard)
		return;
	m_bDualoutputMenuShow = false;
	m_dualMenu.reset();
	pls_flush_style(ui->dualOutputIconLabel, "state", ui->dualOutputBtn->isEnabled() ? QStringLiteral("normal") : QStringLiteral("disabled"));
	pls_flush_style(ui->arrowIconLabel, "state", QStringLiteral("normal"));
	QSignalBlocker blocker(ui->EnableSwitch);
	ui->EnableSwitch->setChecked(m_active);
}

bool ChannelConfigPannel::eventFilter(QObject *watched, QEvent *event)
{
	if (m_bDualoutputMenuShow && event->type() == QEvent::MouseButtonPress) {
		auto *mouseEvent = static_cast<QMouseEvent *>(event);
		const auto localPos = ui->EnableSwitch->mapFromGlobal(mouseEvent->globalPosition().toPoint());
		if (ui->EnableSwitch->rect().contains(localPos)) {
			cancelDualOutputMenu();
			return true;
		}
	}

	if (watched == ui->dualOutputBtn) {
		const auto eventType = event->type();
		const bool isHoverEvent = eventType == QEvent::Enter || eventType == QEvent::HoverEnter || eventType == QEvent::MouseMove || eventType == QEvent::HoverMove;
		const bool isLeaveEvent = eventType == QEvent::Leave || eventType == QEvent::HoverLeave;
		const bool isPressEvent = eventType == QEvent::MouseButtonPress;
		const bool isReleaseEvent = eventType == QEvent::MouseButtonRelease;
		if (isHoverEvent || isLeaveEvent || isPressEvent || isReleaseEvent) {
			const QString state = !ui->dualOutputBtn->isEnabled()                                         ? QStringLiteral("disabled")
					      : isPressEvent                                                          ? QStringLiteral("pressed")
					      : (isHoverEvent || (isReleaseEvent && ui->dualOutputBtn->underMouse())) ? QStringLiteral("hover")
														      : QStringLiteral("normal");
			pls_flush_style(ui->dualOutputIconLabel, "state", state);
			pls_flush_style(ui->arrowIconLabel, "state", state);
		}
	}

	return QFrame::eventFilter(watched, event);
}

void ChannelConfigPannel::cancelDualOutputMenu()
{
	m_bDualoutputMenuShow = false;
	if (m_dualMenu)
		m_dualMenu->close();
	QSignalBlocker blocker(ui->EnableSwitch);
	ui->EnableSwitch->setChecked(m_active);
}

void ChannelConfigPannel::showMenu()
{
	pls_check_app_exiting();
	if (!m_channel)
		return;
	const auto channelUuid = m_channel->uuid();

	QMenu menu;
	QPointer<ChannelConfigPannel> panelGuard(this);
	connect(this, &QObject::destroyed, &menu, [&menu]() { menu.close(); });
	menu.setObjectName(QStringLiteral("channelActionsMenu"));
	pls_use_css(&menu, QStringLiteral("ChannelMenus"));
	const auto platform = m_channel->platform();
	const bool isCustomRtmp = m_channel->isCustomRtmp();
	const bool isBand = platform && platform->id() == pls::PlatformId::Band;
	auto *shareAction = menu.addAction(platformTr(QStringLiteral("Channels.Share")));
	shareAction->setEnabled(!m_loading && !isCustomRtmp && !isBand && platform && platform->id() != pls::PlatformId::Soop);
	if (isCustomRtmp) {
		auto *editAction = menu.addAction(platformTr("Channels.CustomChannelSettings"));
		connect(editAction, &QAction::triggered, this, [this]() { emit showLiveInfoRequested(m_channel); });
	}
	for (const auto &extra : m_channel->extraMenuActions()) {
		auto *action = menu.addAction(extra.text);
		connect(action, &QAction::triggered, this, [callback = extra.action]() {
			if (callback)
				callback();
		});
	}
	menu.addSeparator();
	auto *disconnectAction = menu.addAction(platformTr(QStringLiteral("Channels.Disconnect")));
	disconnectAction->setEnabled(!m_live);

	const int menuWidth = qMax(162, menu.sizeHint().width());
	menu.setFixedWidth(menuWidth);

	auto *chosen = menu.exec(ui->ConfigBtn->mapToGlobal(QPoint(0, ui->ConfigBtn->height())));
	if (!panelGuard || !m_channel || m_channel->uuid() != channelUuid)
		return;
	const auto currentChannel = m_channel;
	if (chosen == shareAction) {
		PLS_INFO("ChannelDashboard", "ChannelConfigPannel shareAction clicked");
		emit shareRequested(currentChannel);
	} else if (chosen == disconnectAction) {
		PLS_INFO("ChannelDashboard", "ChannelConfigPannel disconnectAction clicked");
		emit disconnectRequested(currentChannel);
	}
}

void ChannelConfigPannel::updateEnableSwitchToolTip()
{
	bool checked = ui->EnableSwitch->isChecked();
	const QString toolTipText = platformTr(checked ? "Channels.EnableTip" : "Channels.DisableTip");
	ui->EnableSwitch->setToolTip(toolTipText);
	ui->EnableSwitch->setAccessibleName(toolTipText);
}
