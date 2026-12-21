/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "ChannelDashboard.h"

#include "ChannelDashboardView.h"
#include "DashboardStateStore.h"
#include "GlobalDockStateHelper.h"
#include "PlatformCatalog.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include <QApplication>
#include <QAction>
#include <QDockWidget>
#include <QFormLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLabel>
#include <QMainWindow>
#include <QScreen>
#include <QSizePolicy>
#include <QStackedWidget>
#include <QStringList>
#include <QThread>
#include <QVBoxLayout>
#include <QWidget>

#include "PlatformLocale.h"

#include <EventBus.h>
#include <FrontendStreamingState.h>
#include <ISideBar.h>
#include <InstanceManager.h>
#include <ChannelLoginFailureLog.h>
#include <liblog.h>
#include <libprism.h>
#include <libutils-api.h>
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <obs.h>
#include <util/bmem.h>
#include <util/config-file.h>

std::shared_ptr<ChannelDashboard> queryChannelDashboard()
{
	return pls_query_instance<ChannelDashboard>(pls::IID::ChannelDashboard);
}

namespace {
constexpr auto kMultistreamDockId = "prismMultistreamControlDock";
constexpr int kInitialDockGap = 8;
constexpr int kInitialDockWidth = 286;
constexpr int kInitialDockHeight = 590;
constexpr int kMinimumDockWidth = 152;
constexpr int kMinimumDockHeight = 114;
constexpr int kTokenExpiredLoginDelayMs = 500;

namespace dashboard_dual_output_provider {

struct StateConnection {
	std::function<void(bool)> callback;
};

void onEnabled(void *data, calldata_t *)
{
	if (auto *connection = static_cast<StateConnection *>(data); connection && connection->callback)
		connection->callback(true);
}

void onDisabled(void *data, calldata_t *)
{
	if (auto *connection = static_cast<StateConnection *>(data); connection && connection->callback)
		connection->callback(false);
}

void *connectStateChanged(QObject *owner, std::function<void(bool)> callback)
{
	if (!owner)
		return nullptr;
	auto *connection = new StateConnection{std::move(callback)};
	auto *signalHandler = obs_get_signal_handler();
	signal_handler_connect(signalHandler, "prism_dual_output_on", onEnabled, connection);
	signal_handler_connect(signalHandler, "prism_dual_output_off", onDisabled, connection);
	connection->callback(pls_is_dual_output_on());
	return connection;
}

void disconnectStateChanged(void *data)
{
	if (!data)
		return;
	auto *connection = static_cast<StateConnection *>(data);
	auto *signalHandler = obs_get_signal_handler();
	signal_handler_disconnect(signalHandler, "prism_dual_output_on", onEnabled, connection);
	signal_handler_disconnect(signalHandler, "prism_dual_output_off", onDisabled, connection);
	delete connection;
}

} // namespace dashboard_dual_output_provider

void setInitialDockPosition(QMainWindow *mainWindow, QDockWidget *dock)
{
	if (!mainWindow || !dock || !dock->isFloating())
		return;

	const QRect mainRect = mainWindow->frameGeometry();
	const QPoint desiredTopLeft(mainRect.right() + 1 + kInitialDockGap, mainRect.top());
	QScreen *screen = mainWindow->screen();
	if (!screen)
		screen = QApplication::screenAt(mainRect.center());
	if (!screen)
		return;

	const QRect available = screen->availableGeometry();
	QSize dockSize(kInitialDockWidth, kInitialDockHeight);
	dockSize.setWidth(qMin(dockSize.width(), available.width()));
	dockSize.setHeight(qMin(dockSize.height(), available.height()));
	dock->resize(dockSize);

	int x = desiredTopLeft.x();
	if (x + dockSize.width() > available.right() + 1)
		x = available.right() - dockSize.width() + 1;
	const int maxX = qMax(available.left(), available.right() - dockSize.width() + 1);
	const int maxY = qMax(available.top(), available.bottom() - dockSize.height() + 1);
	dock->move(qBound(available.left(), x, maxX), qBound(available.top(), desiredTopLeft.y(), maxY));
}

void resetDockToInitialPosition(QMainWindow *mainWindow, QDockWidget *dock)
{
	if (!mainWindow || !dock)
		return;

	dock->setFloating(true);
	setInitialDockPosition(mainWindow, dock);
}

} // namespace

void ChannelDashboard::dashboardFrontendEventCallback(enum obs_frontend_event event, void *context)
{
	auto *dashboard = static_cast<ChannelDashboard *>(context);
	if (!dashboard || pls_is_app_exiting())
		return;
	pls::observeStreamingEvent(event);
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		if (auto *mainWindow = qobject_cast<QMainWindow *>(static_cast<QWidget *>(obs_frontend_get_main_window()))) {
			if (auto *dock = mainWindow->findChild<QDockWidget *>(QLatin1String(kMultistreamDockId))) {
				if (config_t *userConfig = obs_frontend_get_user_config()) {
					const char *dockState = config_get_string(userConfig, "BasicWindow", "DockState");
					if (!dockState || !*dockState) {
						resetDockToInitialPosition(mainWindow, dock);
						dashboard->setDashboardVisible(true);
					}
				}
			}
		}
		pls_async_call_mt(dashboard, [dashboard]() {
			pls_check_app_exiting();
			dashboard->loadUI();
			dashboard->connectDualOutputProvider();
			pls_async_call_mt(dashboard, [dashboard]() {
				pls_check_app_exiting();
				dashboard->m_globalDockStateHelper.markAppStartupFinished();
			});
		});
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STARTING:
	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
	case OBS_FRONTEND_EVENT_STREAMING_STOPPING:
	case OBS_FRONTEND_EVENT_RECORDING_STARTED:
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTED:
	case OBS_FRONTEND_EVENT_VIRTUALCAM_STARTED:
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
	case OBS_FRONTEND_EVENT_RECORDING_STOPPED:
	case OBS_FRONTEND_EVENT_REPLAY_BUFFER_STOPPED:
	case OBS_FRONTEND_EVENT_VIRTUALCAM_STOPPED:
		if (dashboard->view())
			dashboard->refreshDashboardLiveState();
		break;
	default:
		break;
	}
}

ChannelDashboard::ChannelDashboard(QObject *parent) : QObject(parent), m_stateStore(std::make_unique<DashboardStateStore>())
{
	assertMainThread();
	auto *eventBus = pls_event_bus();
	connect(
		eventBus, &pls::EventBus::prismDocksReset, this,
		[this]() {
			assertMainThread();
			auto *mainWindow = qobject_cast<QMainWindow *>(static_cast<QWidget *>(obs_frontend_get_main_window()));
			if (!mainWindow || !m_dock)
				return;

			resetDockToInitialPosition(mainWindow, m_dock);
			setDashboardVisible(true);
		});
	m_stateStore->load();
}

ChannelDashboard::~ChannelDashboard()
{
	shutdownBestEffort();
}

bool ChannelDashboard::loadUI()
{
	PLS_INFO("ChannelDashboard", "[loadUI] started");
	assertMainThread();
	pls_check_app_exiting(false);
	const bool isAppStartup = m_globalDockStateHelper.isAppStartup();
	const auto loadUi = [this, isAppStartup]() {
		pls_check_app_exiting();
		if (!updateDashboardContent()) {
			PLS_ERROR("ChannelDashboard", "[loadUI] content update failed");
			return;
		}
		if (hasChannelView()) {
			if (m_initState == InitState::ModelReady)
				startFirstLoadUiPlatformInitialization();
		}
		if (!isAppStartup && m_view)
			m_globalDockStateHelper.saveState();
		PLS_INFO("ChannelDashboard", "[loadUI] finished");
	};
	if (isAppStartup) {
		pls_async_call_mt(this, loadUi);
	} else {
		loadUi();
	}
	return true;
}

void ChannelDashboard::unloadUI()
{
	assertMainThread();
	PLS_INFO("ChannelDashboard", "[unloadUI] called");
	pls_check_app_exiting();
	if (m_globalDockStateHelper.isAppStartup() && !m_view)
		return;
	updateDashboardContent();
}

void ChannelDashboard::handleAppLogout()
{
	assertMainThread();
	PLS_INFO("ChannelDashboard", "[handleAppLogout] handling app logout: clearing memory and purging local state files");

	m_pendingTokenExpiredRemovals.clear();
	m_initState = InitState::NotInitialized;

	if (m_stateStore) {
		m_stateStore->resetOnAppLogout();
	}

	if (auto *viewValue = view()) {
		viewValue->clearDashboardRuntime();
		viewValue->initializeDashboard({}, {});
	}
}

bool ChannelDashboard::isUiLoaded() const
{
	return m_view;
}

bool ChannelDashboard::isReady() const
{
	return m_initState == InitState::Ready;
}

bool ChannelDashboard::hasChannelView() const
{
	return !m_view.isNull();
}

void ChannelDashboard::frontendReady(QMainWindow *mainWindow)
{
	assertMainThread();
	PLS_INFO("ChannelDashboard", "[frontendReady] started, mainWindow=%p", mainWindow);
	if (!mainWindow) {
		PLS_WARN("ChannelDashboard", "[frontendReady] rejected: mainWindow is null");
		return;
	}
	registerDockShell();
	obs_frontend_add_event_callback(dashboardFrontendEventCallback, this);
	pls_async_call_mt(this, [this]() {
		setDashboardSideBarEnabled(!m_dock.isNull());
		syncDashboardSideBarChecked(isDashboardVisible());
	});
	PLS_INFO("ChannelDashboard", "[frontendReady] finished");
}

bool ChannelDashboard::registerDockShell()
{
	if (m_dock)
		return true;
	PLS_INFO("ChannelDashboard", "[registerDockShell] started");
	auto *mainWindow = qobject_cast<QMainWindow *>(static_cast<QWidget *>(obs_frontend_get_main_window()));
	if (!mainWindow) {
		PLS_WARN("ChannelDashboard", "[registerDockShell] failed: mainWindow is null");
		return false;
	}

	auto host = std::make_unique<QWidget>();
	host->setObjectName(QStringLiteral("channelDashboardDockHost"));
	host->setMinimumWidth(0);
	host->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
	auto *layout = new QVBoxLayout(host.get());
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);

	if (!obs_frontend_add_dock_by_id(kMultistreamDockId, pls::IChannelDashboard::CHANNEL_DOCK_TITLE, host.get())) {
		PLS_ERROR("ChannelDashboard", "[registerDockShell] failed to register Multistream dock");
		return false;
	}

	auto *dock = qobject_cast<QDockWidget *>(host->parentWidget());
	host.release();
	if (!dock || dock->objectName() != QLatin1String(kMultistreamDockId)) {
		PLS_ERROR("ChannelDashboard", "[registerDockShell] failed: invalid Multistream dock parent");
		obs_frontend_remove_dock(kMultistreamDockId);
		m_dock.clear();
		return false;
	}

	m_dock = dock;
	dock->setMinimumSize(kMinimumDockWidth, kMinimumDockHeight);
	dock->setFloating(false);
	dock->setVisible(true);
	if (auto *action = dock->toggleViewAction()) {
		action->setVisible(true);
		action->setEnabled(true);
		connect(action, &QAction::triggered, this, &ChannelDashboard::syncDashboardSideBarChecked);
	}
	connect(dock, &QDockWidget::visibilityChanged, this, &ChannelDashboard::syncDashboardSideBarChecked);
	if (dock->isVisible())
		dock->raise();
	setDashboardSideBarEnabled(true);
	syncDashboardSideBarChecked(dock->isVisible());
	PLS_INFO("ChannelDashboard", "[registerDockShell] persistent Multistream dock shell registered successfully");
	return true;
}

bool ChannelDashboard::updateDashboardContent()
{
	if (!m_dock && !registerDockShell()) {
		PLS_WARN("ChannelDashboard", "[updateDashboardContent] failed: registerDockShell returned false");
		return false;
	}
	auto *host = m_dock ? m_dock->widget() : nullptr;
	if (!host) {
		PLS_WARN("ChannelDashboard", "[updateDashboardContent] failed: host widget is null");
		return false;
	}
	auto *layout = qobject_cast<QVBoxLayout *>(host->layout());
	if (!layout) {
		PLS_ERROR("ChannelDashboard", "[updateDashboardContent] Multistream dock host layout is unavailable");
		return false;
	}

	if (!m_view) {
		auto viewOwner = std::make_unique<ChannelDashboardView>(*this, host);
		viewOwner->setObjectName(QStringLiteral("channelDashboard"));
		auto *viewValue = viewOwner.get();
		layout->addWidget(viewValue);
		viewOwner.release();

		m_view = viewValue;
		emit pls_event_bus() -> dashboardUiLoadedChanged(true);

		restoreDashboardModel();
		if (isModelReady()) {
			viewValue->initializeDashboard(appliedDashboardPlatforms(), m_stateStore->uiData());
		}
		viewValue->showGlobalLoading(m_initState == InitState::InitializingPlatforms);
		viewValue->refreshSessionPhase();
		PLS_INFO("ChannelDashboard", "[updateDashboardContent] Dashboard content created in persistent dock shell");
	}

	PLS_INFO("ChannelDashboard", "[updateDashboardContent] finished successfully");
	return true;
}

void ChannelDashboard::destroyDashboardContent()
{
	auto *dashboardView = m_view.data();
	if (!dashboardView)
		return;
	if (auto *host = m_dock ? m_dock->widget() : nullptr; host && host->layout())
		host->layout()->removeWidget(dashboardView);
	delete dashboardView;
	m_view.clear();
	PLS_INFO("ChannelDashboard", "[destroyDashboardContent] Dashboard content destroyed; persistent dock shell retained");
}

void ChannelDashboard::destroyDockShell()
{
	PLS_INFO("ChannelDashboard", "[destroyDockShell] destroyDockShell started");
	destroyDashboardContent();
	if (m_dock)
		obs_frontend_remove_dock(kMultistreamDockId);
	m_dock.clear();
	setDashboardSideBarEnabled(false);
	PLS_INFO("ChannelDashboard", "[destroyDockShell] destroyDockShell completed");
}

void ChannelDashboard::syncDashboardSideBarChecked(bool visible)
{
	if (!m_dock) {
		visible = false;
	} else if (const auto action = m_dock->toggleViewAction()) {
		// A tabified dock can report invisible while it remains open in the dock group.
		visible = visible || action->isChecked();
	}
	if (const auto sideBar = pls_query_instance<pls::ISideBar>(pls::IID::SideBar); sideBar)
		sideBar->setChecked(pls::SideBarButtonIndex::ChannelDashboard, visible);
}

void ChannelDashboard::assertMainThread() const
{
	Q_ASSERT(qApp && QThread::currentThread() == qApp->thread());
}

bool ChannelDashboard::isModelReady() const
{
	return m_initState != InitState::NotInitialized;
}

int ChannelDashboard::maxActiveDashboardChannels(pls::DualOutput) const
{
	return 6;
}

pls::ILivePlatformPtr ChannelDashboard::platformId2Ptr(pls::PlatformId platformId) const
{
	return pls_query_instance<pls::ILivePlatform>(pls::IID::LivePlatform, platformId);
}

ChannelDashboardView *ChannelDashboard::view() const
{
	return m_view;
}

void ChannelDashboard::showLoginError(QWidget *parent, const pls::PlatformLoginError &error) const
{
	if (error.canceled)
		return;
	showSimpleError(parent, error.error);
}
void ChannelDashboard::showSimpleError(QWidget *parent, const pls::PlatformError &error) const
{
	if (error.message.isEmpty()) {
		return;
	}
	if (!error.btn.has_value() || error.btn.value().btns.empty()) {
		showSimpleError(parent, error.message);
		return;
	}
	const auto &buttonValue = error.btn.value();
	QMap<QDialogButtonBox::StandardButton, QString> buttons({{QDialogButtonBox::Ok, platformTr("OK")}});
	if (!buttonValue.btns.isEmpty()) {
		buttons = buttonValue.btns;
	}
	auto defaultBtn = buttonValue.defaultBtn.value_or(QDialogButtonBox::StandardButton::Ok);
	auto clickBtn = pls_alert_view(parent, platformTr("Alert.Title"), error.message, buttons, defaultBtn);
	if (buttonValue.act.contains(clickBtn)) {
		buttonValue.act.value(clickBtn)();
	}
}

void ChannelDashboard::showSimpleError(QWidget *parent, const QString &message) const
{
	if (message.isEmpty()) {
		return;
	}
	pls_alert_view(parent, platformTr("Alert.Title"), message, {{QDialogButtonBox::Ok, platformTr("OK")}}, QDialogButtonBox::Ok);
}
bool ChannelDashboard::beginPlatformDisconnect(pls::PlatformId platformId)
{
	if (m_disconnectingPlatforms.contains(platformId))
		return false;
	m_disconnectingPlatforms.insert(platformId);
	return true;
}

pls::PlatformState ChannelDashboard::dashboardData(pls::PlatformId platformId) const
{
	return m_stateStore->platformState(platformId);
}

bool ChannelDashboard::isPlatformConnected(pls::PlatformId platformId) const
{
	assertMainThread();
	if (!hasChannelView() || !isModelReady())
		return false;
	return hasStoredDashboardPlatform(platformId);
}

bool ChannelDashboard::hasStoredDashboardPlatform(pls::PlatformId platformId) const
{
	return !dashboardData(platformId).channels.isEmpty();
}

void ChannelDashboard::restoreSavedNonCustomPlatforms(const pls::ILivePlatforms &platforms)
{
	for (const auto &platform : platforms) {
		if (!platform)
			continue;

		if (!PlatformCatalog::instance().isSupportPlatform(platform)) {
			platform->deactivateAppliedData();
			continue;
		}

		const QString key = pls_platform_id_name(platform->id());
		if (m_stateStore->platformStateJson(platform->id()).isEmpty()) {
			platform->deactivateAppliedData();
			m_stateStore->setPlatformExtensionState(platform->id(), platform->saveDashboardExtensionState());
			continue;
		}
		const auto data = m_stateStore->platformState(platform->id());
		if (data.channels.isEmpty()) {
			platform->deactivateAppliedData();
			m_stateStore->setPlatformState(platform->id(), {});
			m_stateStore->setPlatformExtensionState(platform->id(), platform->saveDashboardExtensionState());
			continue;
		}

		if (platform->apply(data)) {
			continue;
		}

		PLS_WARN("ChannelDashboard", "discard saved platform state that could not be applied: %s", qUtf8Printable(key));
		platform->deactivateAppliedData();
		m_stateStore->setPlatformState(platform->id(), {});
		m_stateStore->setPlatformExtensionState(platform->id(), platform->saveDashboardExtensionState());
	}
	if (m_globalDockStateHelper.isAppStartup())
		m_globalDockStateHelper.restoreState();
	m_stateStore->flushPlatformStateBestEffort();
}

pls::ILivePlatforms ChannelDashboard::appliedDashboardPlatforms() const
{
	pls::ILivePlatforms platforms;
	for (const auto &platform : pls_query_instances<pls::ILivePlatform>(pls::IID::LivePlatform)) {
		if (platform && hasStoredDashboardPlatform(platform->id()) && !platform->getChannels().isEmpty())
			platforms.append(platform);
	}
	return platforms;
}

void ChannelDashboard::restoreDashboardModel()
{
	PLS_INFO("ChannelDashboard", "[restoreDashboardModel] started");
	if (isModelReady()) {
		PLS_INFO("ChannelDashboard", "[restoreDashboardModel] ignored: model already ready");
		return;
	}
	const auto platforms = pls_query_instances<pls::ILivePlatform>(pls::IID::LivePlatform);
	for (const auto &platform : platforms) {
		if (platform)
			platform->restoreDashboardExtensionState(m_stateStore->platformExtensionState(platform->id()));
	}
	restoreSavedNonCustomPlatforms(platforms);
	mergeDashboardUiData(true);
	m_initState = InitState::ModelReady;
	PLS_INFO("ChannelDashboard", "[InitState] Dashboard owner model restored");
}

void ChannelDashboard::startFirstLoadUiPlatformInitialization()
{
	const auto initStateName = pls_enum_2_string(m_initState);
	PLS_INFO("ChannelDashboard", "[startFirstLoadUiPlatformInitialization] started (initState=%s)", initStateName.constData());
	if (m_initState != InitState::ModelReady || !hasChannelView()) {
		PLS_WARN("ChannelDashboard", "[startFirstLoadUiPlatformInitialization] rejected: not model ready or PRISM service not selected");
		return;
	}
	const bool isAppStartup = m_globalDockStateHelper.beginInitialization();
	PLS_INFO("ChannelDashboard", "[startFirstLoadUiPlatformInitialization] source=%s", isAppStartup ? "app-startup" : "service-switch");
	m_initState = InitState::InitializingPlatforms;
	if (auto *dashboardView = view())
		dashboardView->showGlobalLoading(true);
	PLS_INFO("ChannelDashboard", "[startFirstLoadUiPlatformInitialization] platform initialization initiated");
	initializePlatforms();
}

void ChannelDashboard::initializePlatforms()
{
	PLS_INFO("ChannelDashboard", "[initializePlatforms] started");
	m_pendingRefreshWarnings.clear();
	m_pendingRefreshError.reset();
	m_pendingInitPlatforms.clear();

	pls::ILivePlatforms refreshPlatforms;

	for (const auto &platform : pls_query_instances<pls::ILivePlatform>(pls::IID::LivePlatform)) {
		if (!platform || m_pendingInitPlatforms.contains(platform->id()))
			continue;

		if (hasStoredDashboardPlatform(platform->id()) && !platform->getChannels().isEmpty()) {
			m_pendingInitPlatforms.insert(platform->id());
			refreshPlatforms.append(platform);
		} else if (platform->id() == pls::PlatformId::CustomRtmp) {
			m_pendingInitPlatforms.insert(platform->id());
			refreshPlatforms.append(platform);
		}
	}


	if (m_pendingInitPlatforms.isEmpty()) {
		PLS_INFO("ChannelDashboard", "[initializePlatforms] no platforms to initialize");
		finishFirstLoadUiPlatformInitialization();
		return;
	}

	for (const auto &platform : refreshPlatforms)
		refreshOnePlatform(platform);
}

void ChannelDashboard::refreshOnePlatform(const pls::ILivePlatformPtr &platform)
{
	if (!platform)
		return;
	PLS_INFO("ChannelDashboard", "[refreshOnePlatform] started for platform: %s", qUtf8Printable(pls_platform_id_name(platform->id())));
	platform->resetTemporaryDataForChannelRefresh();
	platform->refreshChannels(
		[this, platform](const pls::ILiveChannels &channels) {
			assertMainThread();
			handlePlatformRefreshSuccess(platform, channels);
		},
		[this, platform](const pls::PlatformError &error) {
			assertMainThread();
			handlePlatformRefreshFailure(platform, error);
		},
		[this](const pls::PlatformRefreshWarnings &warnings) {
			assertMainThread();
			m_pendingRefreshWarnings.append(warnings);
		});
}

void ChannelDashboard::handlePlatformRefreshSuccess(const pls::ILivePlatformPtr &platform, const pls::ILiveChannels &channels)
{
	if (!platform || !m_pendingInitPlatforms.contains(platform->id())) {
		PLS_WARN("ChannelDashboard", "[handlePlatformRefreshSuccess] ignored: invalid platform or platform not in pending init");
		return;
	}
	const auto platformId = platform->id();
	PLS_INFO("ChannelDashboard", "[handlePlatformRefreshSuccess] succeeded for %s, channelsCount=%d", qUtf8Printable(pls_platform_id_name(platformId)), static_cast<int>(channels.size()));
	if (channels.isEmpty()) {
		m_stateStore->setPlatformState(platformId, {});
		platform->logout();
		savePlatformExtensionState(platform);
		m_stateStore->flushPlatformStateBestEffort();
		emit pls_event_bus() -> platformConnectionChanged(platformId, false);
	} else {
		storePlatformState(platform->id(), platform->save());
	}
	finishPlatformInit(platform->id());
}

void ChannelDashboard::handlePlatformRefreshFailure(const pls::ILivePlatformPtr &platform, const pls::PlatformError &error)
{
	if (!platform || !m_pendingInitPlatforms.contains(platform->id())) {
		PLS_WARN("ChannelDashboard", "[handlePlatformRefreshFailure] ignored: invalid platform or platform not in pending init");
		return;
	}
	PLS_WARN("ChannelDashboard", "[handlePlatformRefreshFailure] failed for %s", qUtf8Printable(pls_platform_id_name(platform->id())));
	if (error.type == pls::PlatformError::Type::EmptyChannel) {
		if (auto *dashboardView = view()) {
			pls::PlatformError tempErr = error;
			if (error.message.isEmpty()) {
				tempErr.message = platformTr("Channels.EmptyChannelMessage");
			}
			showSimpleError(dashboardView, tempErr);
		}
		removeDashboardPlatform(platform->id(), RemoveUi::IfReady);
	} else if (error.type == pls::PlatformError::Type::TokenExpired) {
		handlePlatformTokenExpired(platform->id(), pls::TokenExpiredSource::RefreshChannel);
	} else if (!error.handledByPlatform && hasChannelView()) {
		m_pendingRefreshError = error;
	}
	finishPlatformInit(platform->id());
}

void ChannelDashboard::finishPlatformInit(pls::PlatformId platformId)
{
	m_pendingInitPlatforms.remove(platformId);
	PLS_INFO("ChannelDashboard", "[finishPlatformInit] platform %s initialized, remainingPending=%d", qUtf8Printable(pls_platform_id_name(platformId)),
		 static_cast<int>(m_pendingInitPlatforms.size()));
	if (m_pendingInitPlatforms.isEmpty() && m_initState == InitState::InitializingPlatforms) {
		finishFirstLoadUiPlatformInitialization();
	}
}

ChannelDashboard::UiData ChannelDashboard::mergeDashboardUiData(bool fullCheck, bool isDefaultActive)
{
	const auto orderedUiData = m_stateStore->orderedUiData(isDefaultActive);
	UiData result = orderedUiData.data;
	const QList<bool> &isNew = orderedUiData.isNew;

	const bool dualOutputEnabled = isDualOutputEnabled();
	const int totalLimit = maxActiveDashboardChannels();
	const int horizontalLimit = maxActiveDashboardChannels(pls::Horizontal);
	const int verticalLimit = maxActiveDashboardChannels(pls::Vertical);

	const auto disable = [](ChannelUiData &item) { item.active = false; };

	const auto policyOf = [this](const ChannelUiData &item) {
		const auto platform = platformId2Ptr(item.platformId);
		return platform ? platform->dashboardChannelActivePolicy(platform->getChannelById(item.channelId)) : pls::DashboardActivationPolicy{};
	};

	const auto activeAndAvailable = [this](const ChannelUiData &item) { return item.active && platformId2Ptr(item.platformId); };

	const auto countActiveBefore = [&result, &activeAndAvailable](int index) {
		int count = 0;
		for (int i = 0; i < index; ++i)
			count += activeAndAvailable(result.channels.at(i)) ? 1 : 0;
		return count;
	};

	const auto countDirectionBefore = [&result, &activeAndAvailable](int index, pls::DualOutput direction) {
		int count = 0;
		for (int i = 0; i < index; ++i) {
			const auto &item = result.channels.at(i);
			count += activeAndAvailable(item) && item.dualOutput == direction ? 1 : 0;
		}
		return count;
	};

	const auto hasActiveSiblingBefore = [&result](int index, const ChannelUiData &item) {
		for (int i = 0; i < index; ++i) {
			const auto &previous = result.channels.at(i);
			if (previous.active && previous.platformId == item.platformId)
				return true;
		}
		return false;
	};

	const auto hasActiveExclusiveBefore = [&result, &policyOf](int index) {
		for (int i = 0; i < index; ++i) {
			const auto &previous = result.channels.at(i);
			if (previous.active && policyOf(previous).exclusiveAcrossDashboard)
				return true;
		}
		return false;
	};

	for (int index = 0; index < result.channels.size(); ++index) {
		if (!fullCheck && !isNew.at(index))
			continue;

		auto &item = result.channels[index];
		if (!activeAndAvailable(item)) {
			continue;
		}

		const auto policy = policyOf(item);
		const int activeBefore = countActiveBefore(index);

		if (policy.exclusiveAcrossDashboard) {
			if (dualOutputEnabled || activeBefore > 0) {
				disable(item);
				continue;
			}
			continue;
		}
		if (hasActiveExclusiveBefore(index)) {
			disable(item);
			continue;
		}

		if (policy.singleActiveWithinPlatform && hasActiveSiblingBefore(index, item)) {
			disable(item);
			continue;
		}

		if (!dualOutputEnabled) {
			if (activeBefore >= totalLimit)
				disable(item);
			continue;
		}

		const int horizontalBefore = countDirectionBefore(index, pls::Horizontal);
		const int verticalBefore = countDirectionBefore(index, pls::Vertical);
		if (!isNew.at(index)) {
			if ((item.dualOutput == pls::Horizontal && horizontalBefore >= horizontalLimit) || (item.dualOutput == pls::Vertical && verticalBefore >= verticalLimit) ||
			    activeBefore >= totalLimit)
				disable(item);
			continue;
		}

		if (activeBefore >= totalLimit) {
			disable(item);
		} else if (horizontalBefore == 0) {
			item.dualOutput = pls::Horizontal;
		} else if (verticalBefore == 0) {
			item.dualOutput = pls::Vertical;
		} else if (horizontalBefore < horizontalLimit) {
			item.dualOutput = pls::Horizontal;
		} else if (verticalBefore < verticalLimit) {
			item.dualOutput = pls::Vertical;
		} else {
			disable(item);
		}
	}

	saveDashboardUiData(result, pls::SaveMode::Deferred);
	return result;
}

void ChannelDashboard::selectNewExclusiveChannel(const UiData &before, UiData &after)
{
	if (isDualOutputEnabled())
		return;

	const auto isNewChannel = [&before](const auto &item) {
		return std::none_of(before.channels.cbegin(), before.channels.cend(),
				    [&item](const auto &previous) { return previous.platformId == item.platformId && previous.channelId == item.channelId; });
	};
	const auto newExclusive = std::find_if(after.channels.cbegin(), after.channels.cend(), [this, &isNewChannel](const auto &item) {
		if (!isNewChannel(item))
			return false;
		const auto platform = platformId2Ptr(item.platformId);
		const auto channel = platform ? platform->getChannelById(item.channelId) : nullptr;
		return channel && platform->dashboardChannelActivePolicy(channel).exclusiveAcrossDashboard;
	});
	if (newExclusive == after.channels.cend())
		return;

	for (auto &item : after.channels) {
		const bool active = item.platformId == newExclusive->platformId && item.channelId == newExclusive->channelId;
		item.active = active;
	}
}

void ChannelDashboard::finishFirstLoadUiPlatformInitialization()
{
	pls_check_app_exiting();
	if (m_initState != InitState::InitializingPlatforms || !m_pendingInitPlatforms.isEmpty())
		return;
	const bool isAppStartup = m_globalDockStateHelper.isCurrentInitializationFromAppStartup();
	PLS_INFO("ChannelDashboard", "[finishFirstLoadUiPlatformInitialization] source=%s", isAppStartup ? "app-startup" : "service-switch");
	const auto activePlatforms = appliedDashboardPlatforms();
	mergeDashboardUiData(false, false);
	m_initState = InitState::Ready;
	if (m_dualOutputConnection)
		onDualOutputStateChanged(isDualOutputEnabled());
	const auto ui = m_stateStore->uiData();
	logInitializedPlatformChannels(activePlatforms, ui);
	if (auto *dashboardView = view(); dashboardView && hasChannelView()) {
		dashboardView->initializeDashboard(activePlatforms, ui);
		dashboardView->showGlobalLoading(false);
	}
	emit pls_event_bus() -> channelRefreshCompleted();
	PLS_INFO("ChannelDashboard", "[InitState] first LoadUI platform initialization completed");
	flushRefreshErrors();
	m_globalDockStateHelper.finishInitialization();
}

void ChannelDashboard::logInitializedPlatformChannels(const pls::ILivePlatforms &platforms, const UiData &ui) const
{
	QStringList platformLogs;
	int totalActiveCount = 0;

	for (const auto &platform : platforms) {
		if (!platform)
			continue;

		const auto channels = platform->getChannels();
		if (channels.isEmpty())
			continue;

		QStringList activeChannelNames;
		int activeCount = 0;
		for (const auto &channel : channels) {
			if (!channel)
				continue;

			const auto uiChannel = std::find_if(ui.channels.cbegin(), ui.channels.cend(), [platformId = platform->id(), channelId = channel->id()](const auto &item) {
				return item.platformId == platformId && item.channelId == channelId;
			});
			if (uiChannel != ui.channels.cend() && uiChannel->active) {
				++activeCount;
				activeChannelNames.append(pls_masking_person_info(channel->name()));
			}
		}

		const auto platformName = pls_platform_id_name(platform->id());
		const auto channelNames = activeChannelNames.join(QStringLiteral(","));
		totalActiveCount += activeCount;
		platformLogs.append(
			QStringLiteral("platform=%1 channelCount=%2 activeCount=%3 channels=[%4]").arg(platformName).arg(static_cast<int>(channels.size())).arg(activeCount).arg(channelNames));
	}

	const auto logPrefix = QStringLiteral("[logInitializationChannels] source=initialization activeCount=%1").arg(totalActiveCount);
	const auto logMessage = platformLogs.isEmpty() ? logPrefix : logPrefix + QStringLiteral("\n") + platformLogs.join(QStringLiteral("\n"));
	PLS_INFO("ChannelDashboard", "%s", qUtf8Printable(logMessage));
}

void ChannelDashboard::flushRefreshErrors()
{
	QWidget *dockParent = view() ? view()->parentWidget() : nullptr;
	while (!m_pendingRefreshWarnings.isEmpty()) {
		const auto warning = m_pendingRefreshWarnings.takeFirst();
		if (!warning.handledByPlatform)
			showSimpleError(dockParent, warning);
	}

	if (!m_pendingRefreshError.has_value())
		return;

	const auto error = m_pendingRefreshError.value();
	m_pendingRefreshError.reset();
	if (!error.handledByPlatform)
		showSimpleError(dockParent, error);
}

void ChannelDashboard::setDashboardSideBarEnabled(bool enabled)
{
	const auto sideBar = pls_query_instance<pls::ISideBar>(pls::IID::SideBar);
	if (!sideBar)
		return;
	if (auto *widget = sideBar->widget(pls::SideBarButtonIndex::ChannelDashboard)) {
		widget->setVisible(enabled);
		widget->setEnabled(enabled);
	}
	if (!enabled)
		sideBar->setChecked(pls::SideBarButtonIndex::ChannelDashboard, false);
}

void ChannelDashboard::storePlatformState(pls::PlatformId platformId, const pls::PlatformState &data)
{
	m_stateStore->setPlatformState(platformId, data);
	m_stateStore->flushPlatformStateBestEffort();
}

bool ChannelDashboard::refreshPlatformConnection(pls::PlatformId platformId)
{
	assertMainThread();
	if (!isReady() || !hasStoredDashboardPlatform(platformId)) return false;
	const auto platform = platformId2Ptr(platformId);
	if (!platform) return false;
	platform->refreshChannels([this, platform, platformId](const pls::ILiveChannels &channels) {
		assertMainThread();
		if (!hasStoredDashboardPlatform(platformId)) return;
		if (channels.isEmpty()) { removeDashboardPlatform(platformId, RemoveUi::IfReady); return; }
		const auto before = m_stateStore->uiData();
		storePlatformState(platformId, platform->save());
		auto ui = mergeDashboardUiData();
		if (auto *dashboardView = view())
			ui = dashboardView->updatePlatformChannels(platform, ui, pls::IChannelDashboard::UpdateReason::Refresh);
		saveDashboardUiData(ui, pls::SaveMode::Immediate);
		emitDashboardActiveDiff(before, ui);
	}, [this, platformId](const pls::PlatformError &error) {
		assertMainThread();
		if (error.handledByPlatform) return;
		if (error.type == pls::PlatformError::Type::EmptyChannel) {
			removeDashboardPlatform(platformId, RemoveUi::IfReady);
		} else if (error.type == pls::PlatformError::Type::TokenExpired) {
			handlePlatformTokenExpired(platformId, pls::TokenExpiredSource::RefreshChannel);
		}
	});
	return true;
}

bool ChannelDashboard::invalidatePlatformConnection(pls::PlatformId platformId)
{
	assertMainThread();
	return removeDashboardPlatform(platformId, RemoveUi::IfReady);
}

void ChannelDashboard::updateChannelUI(const pls::ILiveChannelPtr &channel)
{
	assertMainThread();
	if (!channel)
		return;

	if (auto *dashboardView = view())
		dashboardView->updateChannelUI(channel);
}

pls::ILiveChannels ChannelDashboard::activeChannels(bool displayed, pls::DualOutput ouput) const
{
	if (!hasChannelView() || !isModelReady())
		return {};
	const auto channelsInDashboardOrder = [this](const pls::ILiveChannels &channels) {
		if (auto *dashboardView = view())
			return dashboardView->channelsInDisplayOrder(channels);
		return channels;
	};

	pls::ILiveChannels channels;
	const auto activePlatforms = appliedDashboardPlatforms();
	for (const auto &item : m_stateStore->uiData().channels) {
		if (!(displayed ? item.visible : item.active))
			continue;
		if (ouput != pls::All && item.dualOutput != ouput)
			continue;
		const auto platformIt = std::find_if(activePlatforms.cbegin(), activePlatforms.cend(), [&item](const auto &candidate) { return candidate && candidate->id() == item.platformId; });
		if (platformIt == activePlatforms.cend())
			continue;
		if (const auto channel = (*platformIt)->getChannelById(item.channelId); channel)
			channels.append(channel);
	}
	return channelsInDashboardOrder(channels);
}

pls::ILiveChannels ChannelDashboard::activeChannelsV2(ChannelScope scope, pls::DualOutput output) const
{
	assertMainThread();
	return scope == ChannelScope::Living ? pls::ILiveChannels{} : activeChannels(false, output);
}

void ChannelDashboard::connectDualOutputProvider()
{
	assertMainThread();
	if (m_dualOutputConnection)
		return;
	m_dualOutputConnection = dashboard_dual_output_provider::connectStateChanged(this, [this](bool enabled) { onDualOutputStateChanged(enabled); });
	if (m_dualOutputConnection && isModelReady())
		onDualOutputStateChanged(isDualOutputEnabled());
}

pls::DualOutput ChannelDashboard::getDualOutput(const QString &channelUuid) const
{
	for (const auto &item : m_stateStore->uiData().channels) {
		const QString uuid = pls_platform_id_name(item.platformId) + QLatin1Char('-') + item.channelId;
		if (uuid == channelUuid)
			return item.dualOutput;
	}
	return pls::Horizontal;
}

bool ChannelDashboard::isDualOutputEnabled() const
{
	return pls_is_dual_output_on();
}

bool ChannelDashboard::isExclusiveChannel(const pls::ILiveChannelPtr &channel) const
{
	const auto platform = channel ? channel->platform() : nullptr;
	if (!platform)
		return false;
	return platform->dashboardChannelActivePolicy(channel).exclusiveAcrossDashboard;
}

QString ChannelDashboard::platformDisplayName(const pls::ILiveChannelPtr &channel)
{
	if (!channel)
		return {};

	const auto platform = channel->platform();
	if (!platform)
		return channel->name();

	if (const auto customPlatform = std::dynamic_pointer_cast<pls::ICustomRtmpPlatform>(platform)) {
		const QString customName = customPlatform->channelName(channel);
		if (!customName.isEmpty())
			return customName;
	}

	const QString displayName = platform->displayName();
	return displayName.isEmpty() ? channel->name() : displayName;
}

bool ChannelDashboard::isExclusivePlatformSelect() const
{
	for (const auto &channel : activeChannelsV2(ChannelScope::All)) {
		if (!isExclusiveChannel(channel))
			continue;
		return true;
	}
	return false;
}

void ChannelDashboard::refreshChannelUi()
{
	if (auto *dashboardView = view())
		dashboardView->refreshDirectionStates(m_stateStore->uiData());
}

void ChannelDashboard::onDualOutputStateChanged(bool)
{
	assertMainThread();
	if (!isModelReady())
		return;
	mergeDashboardUiData(true);
	refreshChannelUi();
}

pls::IChannelDashboard::UiData ChannelDashboard::dashboardUiData() const
{
	return m_stateStore->uiData();
}

void ChannelDashboard::saveDashboardUiData(const pls::IChannelDashboard::UiData &data, pls::SaveMode mode)
{
	m_stateStore->saveUiData(data, mode);
}

void ChannelDashboard::emitDashboardActiveDiff(const pls::IChannelDashboard::UiData &before, const pls::IChannelDashboard::UiData &after) const
{
	const auto findChannel = [](const UiData &data, pls::PlatformId platformId, const QString &channelId) {
		return std::find_if(data.channels.cbegin(), data.channels.cend(), [platformId, &channelId](const auto &item) { return item.platformId == platformId && item.channelId == channelId; });
	};

	for (const auto &oldItem : before.channels) {
		const auto current = findChannel(after, oldItem.platformId, oldItem.channelId);
		if (oldItem.active && (current == after.channels.cend() || !current->active))
			emit pls_event_bus() -> channelActiveChanged(oldItem.platformId, oldItem.channelId, false);
	}
	for (const auto &current : after.channels) {
		const auto oldItem = findChannel(before, current.platformId, current.channelId);
		if (current.active && (oldItem == before.channels.cend() || !oldItem->active))
			emit pls_event_bus() -> channelActiveChanged(current.platformId, current.channelId, true);
	}
}

bool ChannelDashboard::commitDashboardLoginResult(const pls::ILivePlatformPtr &platform, const pls::PlatformLoginResult &result, QWidget *errorParent, bool showErrors, bool activateNewChannels)
{
	const QString platformName = platform ? pls_platform_id_name(platform->id()) : QStringLiteral("null");
	const int channelsCount = static_cast<int>(result.channels.size());
	PLS_INFO("ChannelDashboard", "[commitDashboardLoginResult] started for platform: %s (channelsCount=%d)", qUtf8Printable(platformName), channelsCount);
	if (!platform || result.channels.isEmpty()) {
		PLS_WARN("ChannelDashboard", "[commitDashboardLoginResult] failed for platform: %s (empty channel result)", qUtf8Printable(platformName));
		if (showErrors)
			showSimpleError(errorParent, platformTr("Channels.EmptyChannelMessage"));
		return false;
	}

	pls::PlatformState data{result.token, result.channels};
	if (!platform->apply(data)) {
		PLS_WARN("ChannelDashboard", "[commitDashboardLoginResult] failed for platform: %s (unable to apply channel data)", qUtf8Printable(platformName));
		if (showErrors)
			showSimpleError(errorParent, QStringLiteral("Unable to apply the selected channel data.")); // TODO: Translate this error.
		return false;
	}
	if (!m_stateStore->saveUserLogin(platform->id(), data)) {
		platform->deactivateAppliedData();
		PLS_WARN("ChannelDashboard", "could not save account connection for %s", qUtf8Printable(platformName));
		if (showErrors)
			showSimpleError(errorParent, platformTr("Channels.CannotSaveConnection"));
		return false;
	}
	savePlatformExtensionState(platform);
	const auto before = m_stateStore->uiData();
	auto ui = mergeDashboardUiData(false, activateNewChannels);
	if (activateNewChannels)
		selectNewExclusiveChannel(before, ui);
	if (auto dashboardValue = view()) {
		dashboardValue->updatePlatformChannels(platform, ui, pls::IChannelDashboard::UpdateReason::Login);
	}
	saveDashboardUiData(ui, pls::SaveMode::Immediate);
	emitDashboardActiveDiff(before, ui);
	m_pendingTokenExpiredRemovals.remove(platform->id());
	emit pls_event_bus() -> platformConnectionChanged(platform->id(), true);
	PLS_INFO("ChannelDashboard", "[commitDashboardLoginResult] succeeded for platform: %s, channelsCount=%d", qUtf8Printable(platformName), channelsCount);
	return true;
}

void ChannelDashboard::savePlatformExtensionState(const pls::ILivePlatformPtr &platform)
{
	if (!platform)
		return;
	m_stateStore->setPlatformExtensionState(platform->id(), platform->saveDashboardExtensionState());
	m_stateStore->flushPlatformStateBestEffort();
}

void ChannelDashboard::loginDashboard(pls::PlatformId platformId, QWidget *parent, std::function<void(bool)> &&callback)
{
	assertMainThread();
	const QString platformName = pls_platform_id_name(platformId);
	PLS_INFO("ChannelDashboard", "[loginDashboard] started for platform: %s", qUtf8Printable(platformName));
	pls_check_app_exiting(callback(false));
	if (!isModelReady()) {
		PLS_WARN("ChannelDashboard", "[loginDashboard] rejected for platform: %s (model is not ready)", qUtf8Printable(platformName));
		callback(false);
		return;
	}
	const auto platform = platformId2Ptr(platformId);
	if (!platform || platformId == pls::PlatformId::CustomRtmp || m_pendingInitPlatforms.contains(platformId)) {
		PLS_WARN("ChannelDashboard", "[loginDashboard] rejected for platform: %s (invalid platform, custom RTMP, or platform in pending init)", qUtf8Printable(platformName));
		callback(false);
		return;
	}
	QPointer<QWidget> parentGuard(parent);
	auto completion = std::make_shared<std::function<void(bool)>>(std::move(callback));
	auto finish = [this, parentGuard, completion, platformId, platformName](bool success, int channelsCount, pls::PlatformLoginError error, bool showError) {
		if (auto *dashboardView = view())
			dashboardView->showGlobalLoading(false);
		if (success) {
			PLS_INFO("ChannelDashboard", "[loginDashboard] succeeded for platform: %s, channelsCount=%d", qUtf8Printable(platformName), channelsCount);
			m_globalDockStateHelper.saveState();
		} else {
			PLS_WARN("ChannelDashboard", "[loginDashboard] failed for platform: %s (channelsCount=%d, canceled=%s)", qUtf8Printable(platformName), channelsCount,
				 pls_bool_2_string(error.canceled));
			if (!error.canceled) {
				pls::logChannelLoginFailure(platformName);
			}

			if (showError) {
				const bool tokenExpired = error.error.type == pls::PlatformError::Type::TokenExpired;
				const bool kickTokenExpired = !error.canceled && platformId == pls::PlatformId::Kick && tokenExpired;
				if (kickTokenExpired)
					handlePlatformTokenExpired(platformId, pls::TokenExpiredSource::LoginChannel, parentGuard.data());
				else
					showLoginError(parentGuard, error);
			}
		}
		(*completion)(success);
	};
	platform->login(
		pls::PlatformLoginSource::User, parent,
		[this] {
			if (auto *dashboardView = view())
				dashboardView->showGlobalLoading(true);
		},
		[this, parentGuard, platform, finish, platformId, platformName](pls::PlatformLoginResult result) {
			pls_async_call_mt(this, [this, parentGuard, platform, finish, platformId, platformName, result = std::move(result)] {
				pls_check_app_exiting();
				if (hasStoredDashboardPlatform(platformId)) {
					PLS_INFO("ChannelDashboard", "[loginDashboard] ignore duplicate login success because platform/channel is already added: %s", qUtf8Printable(platformName));
					if (auto *dashboardView = view())
						dashboardView->showGlobalLoading(false);
					return;
				}
				const int channelsCount = static_cast<int>(result.channels.size());
				if (!commitDashboardLoginResult(platform, result, parentGuard, true, true)) {
					savePlatformExtensionState(platform);
					finish(false, channelsCount, {}, false);
					return;
				}
				finish(true, channelsCount, {}, false);
			});
		},
		[this, finish, platformId, platformName](pls::PlatformLoginError error) {
			pls_async_call_mt(this, [this, finish, platformId, platformName, error] {
				pls_check_app_exiting();
				if (hasStoredDashboardPlatform(platformId)) {
					PLS_INFO("ChannelDashboard", "[loginDashboard] ignore login failure because platform/channel is already added: %s", qUtf8Printable(platformName));
					if (auto *dashboardView = view())
						dashboardView->showGlobalLoading(false);
					return;
				}
				auto loginError = error;
				if (loginError.error.type == pls::PlatformError::Type::EmptyChannel && loginError.error.message.isEmpty())
					loginError.error.message = platformTr("Channels.EmptyChannelMessage");
				finish(false, 0, loginError, true);
			});
		});
}

void ChannelDashboard::disconnectDashboardPlatform(pls::PlatformId platformId)
{
	const QString platformName = pls_platform_id_name(platformId);
	PLS_INFO("ChannelDashboard", "[disconnectDashboardPlatform] removing for platform: %s", qUtf8Printable(platformName));
	if (platformId == pls::PlatformId::CustomRtmp || !hasStoredDashboardPlatform(platformId)) {
		PLS_WARN("ChannelDashboard", "[disconnectDashboardPlatform] rejected for platform: %s (custom RTMP or not stored)", qUtf8Printable(platformName));
		return;
	}
	const auto platform = platformId2Ptr(platformId);
	if (!platform || !beginPlatformDisconnect(platformId)) {
		PLS_WARN("ChannelDashboard", "[disconnectDashboardPlatform] rejected for platform: %s (platform unavailable or disconnect already in progress)", qUtf8Printable(platformName));
		return;
	}

	platform->disconnect([this, platform, platformId, platformName] {
		pls_check_app_exiting();
		PLS_INFO("ChannelDashboard", "[disconnectDashboardPlatform] platform disconnect callback received for: %s", qUtf8Printable(platformName));
		finishDashboardPlatformRemoval(platformId, platform, RemoveUi::IfReady, false);
	});
}

bool ChannelDashboard::removeDashboardPlatform(pls::PlatformId platformId, RemoveUi removeUi)
{
	const QString platformName = pls_platform_id_name(platformId);
	const auto removeUiName = pls_enum_2_string(removeUi);
	PLS_INFO("ChannelDashboard", "[removeDashboardPlatform] started for platform: %s (removeUi=%s)", qUtf8Printable(platformName), removeUiName.constData());
	if (platformId == pls::PlatformId::CustomRtmp) {
		PLS_ERROR("ChannelDashboard", "[removeDashboardPlatform] platform cannot be removed by Dashboard platform id: %s", qUtf8Printable(platformName));
		return false;
	}

	if (!hasStoredDashboardPlatform(platformId)) {
		PLS_WARN("ChannelDashboard", "[removeDashboardPlatform] rejected for platform: %s (not stored)", qUtf8Printable(platformName));
		return false;
	}
	const auto platform = platformId2Ptr(platformId);
	if (!platform || !beginPlatformDisconnect(platformId)) {
		PLS_WARN("ChannelDashboard", "[removeDashboardPlatform] rejected for platform: %s (platform unavailable or disconnect in progress)", qUtf8Printable(platformName));
		return false;
	}
	finishDashboardPlatformRemoval(platformId, platform, removeUi, true);
	return true;
}

void ChannelDashboard::finishDashboardPlatformRemoval(pls::PlatformId platformId, const pls::ILivePlatformPtr &platform, RemoveUi removeUi, bool callLogout)
{
	const QString platformName = pls_platform_id_name(platformId);
	PLS_INFO("ChannelDashboard", "[finishDashboardPlatformRemoval] starting removal for platform: %s (callLogout=%s)", qUtf8Printable(platformName), pls_bool_2_string(callLogout));
	m_stateStore->setPlatformState(platformId, {});

	pls::IChannelDashboard::UiData finalUi;
	for (const auto &channel : m_stateStore->uiData().channels) {
		if (channel.platformId != platformId)
			finalUi.channels.append(channel);
	}
	if (callLogout)
		platform->logout();
	savePlatformExtensionState(platform);
	if (removeUi == RemoveUi::IfReady && isReady()) {
		const auto dashboardValue = view();
		if (dashboardValue)
			finalUi = dashboardValue->updatePlatformChannels(platform, finalUi, pls::IChannelDashboard::UpdateReason::Disconnect);
	}
	m_stateStore->flushPlatformStateBestEffort();
	saveDashboardUiData(finalUi, pls::SaveMode::Immediate);
	m_disconnectingPlatforms.remove(platformId);
	m_pendingTokenExpiredRemovals.remove(platformId);
	emit pls_event_bus() -> platformConnectionChanged(platformId, false);
	PLS_INFO("ChannelDashboard", "[finishDashboardPlatformRemoval] completed for platform: %s", qUtf8Printable(platformName));
}

void ChannelDashboard::refreshDashboardLiveState()
{
	assertMainThread();
	pls_check_app_exiting();

	const auto phase = pls::frontendStreamingEvent();
	if (auto *dashboardView = view())
		dashboardView->refreshSessionPhase();

	if (phase != OBS_FRONTEND_EVENT_STREAMING_STOPPED)
		return;

	const auto expiredPlatforms = m_pendingTokenExpiredRemovals;
	m_pendingTokenExpiredRemovals.clear();
	for (const auto platformId : expiredPlatforms)
		removeDashboardPlatform(platformId, RemoveUi::IfReady);
}

void ChannelDashboard::finishCustomAction(const pls::ICustomRtmpPlatformPtr &custom, CustomCompletion completion, bool activateNewChannels)
{
	PLS_INFO("ChannelDashboard", "[finishCustomAction] starting custom mutation");
	const auto platformData = custom->save();
	storePlatformState(pls::PlatformId::CustomRtmp, platformData);
	const auto before = m_stateStore->uiData();
	auto ui = mergeDashboardUiData(false, activateNewChannels);
	if (activateNewChannels)
		selectNewExclusiveChannel(before, ui);
	if (auto dashboardValue = view()) {
		dashboardValue->updatePlatformChannels(custom, ui, pls::IChannelDashboard::UpdateReason::CustomMutation);
	}
	saveDashboardUiData(ui, pls::SaveMode::Immediate);
	emitDashboardActiveDiff(before, ui);
	PLS_INFO("ChannelDashboard", "[finishCustomAction] custom mutation completed successfully");
	completion(true);
}

void ChannelDashboard::runCustomOperation(CustomCompletion callback, const CustomOperation &operation, bool activateNewChannels)
{
	assertMainThread();
	const auto custom = pls_query_instance<pls::ICustomRtmpPlatform>(pls::IID::LivePlatform, pls::PlatformId::CustomRtmp);
	if (!custom) {
		PLS_WARN("ChannelDashboard", "[runCustomOperation] failed: CustomRtmp platform instance is null");
		callback(false);
		return;
	}
	auto started = [this] {
		if (auto *dashboardView = view())
			dashboardView->showGlobalLoading(true);
	};
	auto stopLoading = [this] {
		if (auto *dashboardView = view())
			dashboardView->showGlobalLoading(false);
	};
	operation(
		std::move(started),
		[this, callback, stopLoading, activateNewChannels] {
			const auto custom = pls_query_instance<pls::ICustomRtmpPlatform>(pls::IID::LivePlatform, pls::PlatformId::CustomRtmp);
			finishCustomAction(
				custom,
				[callback, stopLoading](bool success) {
					pls_check_app_exiting();
					stopLoading();
					callback(success);
				},
				activateNewChannels);
		},
		[this, callback, stopLoading](pls::PlatformOperationError error) {
			pls_check_app_exiting();
			if (error.error.type == pls::PlatformError::Type::TokenExpired)
				handlePlatformTokenExpired(pls::PlatformId::CustomRtmp, pls::TokenExpiredSource::Other, m_dock);
			else
				showLoginError(m_dock, error);
			stopLoading();
			callback(false);
		});
}

void ChannelDashboard::addCustomChannel(const QJsonObject &raw, std::function<void(bool)> &&callback)
{
	PLS_INFO("ChannelDashboard", "[addCustomChannel] started");
	auto okCb = [raw, this](auto &&started, auto &&ok, auto &&failed) {
		const auto custom = pls_query_instance<pls::ICustomRtmpPlatform>(pls::IID::LivePlatform, pls::PlatformId::CustomRtmp);
		custom->addCustomChannel(raw, m_dock, std::move(started), std::move(ok), std::move(failed));
	};
	runCustomOperation(std::move(callback), std::move(okCb), true);
}

void ChannelDashboard::editCustomChannel(const QString &channelId)
{
	auto actionCb = [](bool) {

	};
	//,std::function<void(bool)> &&callback
	PLS_INFO("ChannelDashboard", "[editCustomChannel] started for channelId: %s", qUtf8Printable(channelId));
	auto okCb = [channelId, this](auto &&started, auto &&ok, auto &&failed) {
		const auto custom = pls_query_instance<pls::ICustomRtmpPlatform>(pls::IID::LivePlatform, pls::PlatformId::CustomRtmp);
		custom->editCustomChannel(channelId, m_dock, std::move(started), std::move(ok), std::move(failed));
	};
	runCustomOperation(std::move(actionCb), std::move(okCb));
}

void ChannelDashboard::setDashboardVisible(bool visible, bool focus)
{
	pls_check_app_exiting();
	if (!m_dock)
		return;
	m_dock->setVisible(visible);
	if (visible) {
		m_dock->show();
		m_dock->raise();
		if (focus) {
			m_dock->activateWindow();
			m_dock->setFocus(Qt::OtherFocusReason);
		}
	}
	syncDashboardSideBarChecked(visible);
}

bool ChannelDashboard::isDashboardVisible() const
{
	pls_check_app_exiting(false);
	return m_dock && (m_dock->isVisible() || (m_dock->toggleViewAction() && m_dock->toggleViewAction()->isChecked()));
}

void ChannelDashboard::toggleVisible()
{
	setDashboardVisible(!isDashboardVisible());
}

void ChannelDashboard::shutdownBestEffort()
{
	PLS_INFO("ChannelDashboard", "[shutdownBestEffort] starting Dashboard shutdown cleanup");
	if (m_dualOutputConnection) {
		dashboard_dual_output_provider::disconnectStateChanged(m_dualOutputConnection);
		m_dualOutputConnection = nullptr;
	}
	obs_frontend_remove_event_callback(dashboardFrontendEventCallback, this);
	unloadUI();
	destroyDockShell();
	m_initState = InitState::NotInitialized;
	m_pendingInitPlatforms.clear();

	for (const auto &platform : pls_query_instances<pls::ILivePlatform>(pls::IID::LivePlatform)) {
		if (platform)
			m_stateStore->setPlatformExtensionState(platform->id(), platform->saveDashboardExtensionState());
	}
	m_stateStore->flushAllBestEffort();
	PLS_INFO("ChannelDashboard", "[shutdownBestEffort] Dashboard shutdown cleanup completed");
}

bool ChannelDashboard::handlePlatformTokenExpired(pls::PlatformId platformId, pls::TokenExpiredSource source, QWidget *parent)
{
	const QString platformName = pls_platform_id_name(platformId);
	PLS_INFO("ChannelDashboard", "[handlePlatformTokenExpired] called for platform: %s (source=%d)", qUtf8Printable(platformName), static_cast<int>(source));
	if (qApp && QThread::currentThread() != qApp->thread()) {
		const QPointer<QWidget> parentGuard(parent);
		pls_async_call_mt([this, platformId, source, parentGuard]() { handlePlatformTokenExpired(platformId, source, parentGuard.data()); });
		return false;
	}
	pls_check_app_exiting(false);

	const auto phase = pls::frontendStreamingEvent();
	const bool isLive = phase == OBS_FRONTEND_EVENT_STREAMING_STARTED || phase == OBS_FRONTEND_EVENT_STREAMING_STOPPING;
	if (isLive && source == pls::TokenExpiredSource::StreamStatus) {
		// Preserve the channel while its stream is active.
		return false;
	}

	if (platformId == pls::PlatformId::CustomRtmp)
		return false;

	const QString message = platformTr("Channels.TokenExpired.Message").arg(platformName);
	QWidget *alertParent = parent ? parent : static_cast<QWidget *>(obs_frontend_get_main_window());

	const bool showOkOnly = source == pls::TokenExpiredSource::LoginChannel || (source == pls::TokenExpiredSource::EditLiveInfo && isLive);
	if (showOkOnly) {
		showSimpleError(alertParent, message);
		if (source == pls::TokenExpiredSource::EditLiveInfo && isLive) {
			m_pendingTokenExpiredRemovals.insert(platformId);
			return false;
		}
		removeDashboardPlatform(platformId, RemoveUi::IfReady);
		return true;
	}

	const auto clicked = pls_alert_view(alertParent, platformTr("Alert.Title"), message,
					    {{QDialogButtonBox::Retry, platformTr("Channels.TokenExpired.Reconnect")}, {QDialogButtonBox::Discard, platformTr("Channels.TokenExpired.RemoveChannel")}},
					    QDialogButtonBox::Retry);
	removeDashboardPlatform(platformId, RemoveUi::IfReady);
	if (clicked != QDialogButtonBox::Retry)
		return true;
	QTimer::singleShot(kTokenExpiredLoginDelayMs, this, [this, platformId]() {
		pls_check_app_exiting();
		if (!isPlatformConnected(platformId) && view())
			view()->loginDashboardPlatform(platformId);
	});
	return true;
}
