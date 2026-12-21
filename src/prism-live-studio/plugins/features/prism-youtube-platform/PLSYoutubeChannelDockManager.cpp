/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSYoutubeChannelDockManager.h"

#include "PLSAPICommon.h"
#include "PLSYoutubeChatDock.h"
#include "PLSYoutubeLiveControlDock.h"
#include "PLSYoutubeHelper.h"
#include "YouTubePlatform.h"
#include "YouTubeConfig.h"

#include <EventBus.h>
#include <IChannelDashboard.h>
#include <InstanceManager.h>
#include <PLSBrowserPanel.h>
#include <browser-panel.hpp>
#include <liblog.h>
#include <libutils-api.h>
#include <obs-frontend-api.h>
#include <pls-shared-values.h>

#include <QApplication>
#include <QCloseEvent>
#include <QDockWidget>
#include <QMainWindow>
#include <QPointer>
#include <QScopedValueRollback>
#include <QTimer>

#include <algorithm>
#include <string>

namespace {

constexpr auto kLiveControlDockId = "prismYoutubeLiveControlDock";
constexpr auto kChatDockId = "prismYoutubeChatDock";
constexpr auto kCookieStoragePath = "prism_youtube_cookies";
constexpr QSize kMinimumChatDockSize(152, 114);

PLSYoutubeLiveControlDock *g_liveControlDock = nullptr;
PLSYoutubeChatDock *g_chatDock = nullptr;
QCef *g_cef = nullptr;
QCefCookieManager *g_cookieManager = nullptr;
QTimer *g_cefInitTimer = nullptr;
bool g_cefInitInProgress = false;
bool g_liveControlBrowserReady = false;
bool g_chatBrowserReady = false;
bool g_teardownInProgress = false;
bool g_lifecycleCallbacksRegistered = false;

bool dockConfigured(const QString &pattern)
{
	return youtube::configured() && !pls::platform_url::expanded(pattern, QStringLiteral("channel")).isEmpty();
}

bool needsBrowserInitialization(QWidget *dock, bool browserReady)
{
	return dock && dock->isVisible() && !browserReady;
}

class YoutubeDockEventFilter final : public QObject {
protected:
	bool eventFilter(QObject *watched, QEvent *event) override
	{
		if (!g_teardownInProgress && event && event->type() == QEvent::Close) {
			auto *dock = qobject_cast<QDockWidget *>(watched);
			if (dock && (dock->objectName() == QLatin1String(kLiveControlDockId) || dock->objectName() == QLatin1String(kChatDockId))) {
				static_cast<QCloseEvent *>(event)->ignore();
				dock->hide();
				return true;
			}
		}
		if (event && event->type() == QEvent::Show) {
			const auto isManagedDock = [](QDockWidget *dock) {
				return dock && ((g_liveControlDock && g_liveControlDock->parentWidget() == dock) || (g_chatDock && g_chatDock->parentWidget() == dock));
			};
			auto *dock = qobject_cast<QDockWidget *>(watched);
			if (isManagedDock(dock)) {
				// OBS blocks dock signals when toggling visibility from the Docks menu.
				pls_async_call_mt(dock, [dock, isManagedDock] {
					if (isManagedDock(dock))
						PLSYoutubeChannelDockManager::ensureBrowsersCreated();
				});
			}
		}
		return QObject::eventFilter(watched, event);
	}
};

YoutubeDockEventFilter g_dockEventFilter;

bool shouldShowDockAfterCreation()
{
	const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard);
	return dashboard && dashboard->isReady();
}

bool hasYouTubeChannels()
{
	auto platform = pls_query_instance<pls::ILivePlatform>(pls::IID::LivePlatform, pls::PlatformId::YouTube);
	return platform && !platform->getChannels().empty();
}

} // namespace

void PLSYoutubeChannelDockManager::ensureBrowsersCreated()
{
	pls_check_app_exiting();
	if (g_teardownInProgress || (!g_liveControlDock && !g_chatDock))
		return;
	if (!needsBrowserInitialization(g_liveControlDock, g_liveControlBrowserReady) && !needsBrowserInitialization(g_chatDock, g_chatBrowserReady))
		return;

	initializeCefAsync();
}

void PLSYoutubeChannelDockManager::resetCefInitialization()
{
	if (g_cefInitTimer) {
		QTimer *timer = g_cefInitTimer;
		g_cefInitTimer = nullptr;
		timer->stop();
		timer->deleteLater();
	}

	g_cefInitInProgress = false;
}

QCefCookieManager *PLSYoutubeChannelDockManager::createSharedCookieManager(QCef *cef)
{
	if (g_cookieManager)
		return g_cookieManager;

	if (!cef || !cef->initialized()) {
		PLS_ERROR(MODULE_PlatformService, "PLSYoutubeChannelDockManager: refused to create shared cookie manager before CEF initialization, cef=%p, storagePath=%s", static_cast<void *>(cef),
			  kCookieStoragePath);
		return nullptr;
	}

	g_cookieManager = cef->create_cookie_manager(kCookieStoragePath);
	PLS_INFO(MODULE_PlatformService, "PLSYoutubeChannelDockManager: create shared cookie manager, cef=%p, g_cookieManager=%p", static_cast<void *>(cef), static_cast<void *>(g_cookieManager));
	return g_cookieManager;
}

void PLSYoutubeChannelDockManager::finishCefInitialization()
{
	resetCefInitialization();
	pls_check_app_exiting();
	if (g_teardownInProgress || (!g_liveControlDock && !g_chatDock))
		return;
	if (!needsBrowserInitialization(g_liveControlDock, g_liveControlBrowserReady) && !needsBrowserInitialization(g_chatDock, g_chatBrowserReady))
		return;

	QCef *cef = g_cef;
	QCefCookieManager *cookieManager = createSharedCookieManager(cef);

	if (!cookieManager)
		return;

	initializeDocks(cef, cookieManager);
}

void PLSYoutubeChannelDockManager::initializeDocks(QCef *cef, QCefCookieManager *cookieManager)
{
	pls_check_app_exiting();
	if (g_teardownInProgress || (!g_liveControlDock && !g_chatDock)) {
		return;
	}

	if (!cef || !cookieManager) {
		PLS_ERROR(MODULE_PlatformService, "PLSYoutubeChannelDockManager: YouTube Dock initialization aborted because CEF or the shared cookie manager was unavailable");
		return;
	}

	if (needsBrowserInitialization(g_liveControlDock, g_liveControlBrowserReady))
		g_liveControlBrowserReady = g_liveControlDock->initBrowser(cef, cookieManager);
	if (needsBrowserInitialization(g_chatDock, g_chatBrowserReady))
		g_chatBrowserReady = g_chatDock->initBrowser(cef, cookieManager);
	PLS_INFO(MODULE_PlatformService, "PLSYoutubeChannelDockManager: YouTube Dock initialization status, liveReady=%s, chatReady=%s", pls_bool_2_string(g_liveControlBrowserReady),
		 pls_bool_2_string(g_chatBrowserReady));
}

void PLSYoutubeChannelDockManager::initializeCefAsync()
{
	pls_check_app_exiting();
	static int cefInitAttempts = 0;
	constexpr int kCefInitPollIntervalMs = 500;
	constexpr int kCefInitFastPollAttempts = 40;

	if (g_cefInitInProgress) {
		return;
	}

	g_cefInitInProgress = true;
	cefInitAttempts = 0;

	QPointer<PLSYoutubeLiveControlDock> liveDock(g_liveControlDock);
	QPointer<PLSYoutubeChatDock> chatDock(g_chatDock);
	g_cef = obs_browser_init_panel();
	if (!g_cef) {
		PLS_ERROR(MODULE_PlatformService, "PLSYoutubeChannelDockManager: obs_browser_init_panel() returned null");
		resetCefInitialization();
		return;
	}

	g_cef->init_browser();
	if (g_cef->initialized()) {
		finishCefInitialization();
		return;
	}

	auto *timer = new QTimer(qApp);
	timer->setInterval(kCefInitPollIntervalMs);
	g_cefInitTimer = timer;
	QObject::connect(timer, &QTimer::timeout, timer, [timer, liveDock, chatDock, kCefInitFastPollAttempts] {
		if (pls_is_app_exiting() || g_teardownInProgress || (!liveDock && !chatDock)) {
			resetCefInitialization();
			return;
		}

		if (g_cef && g_cef->initialized()) {
			finishCefInitialization();
			return;
		}

		if (cefInitAttempts < kCefInitFastPollAttempts && ++cefInitAttempts == kCefInitFastPollAttempts) {
			timer->setInterval(1000);
		}
	});
	timer->start();
}

void PLSYoutubeChannelDockManager::createDocks()
{
	pls_check_app_exiting();
	if (g_teardownInProgress) {
		return;
	}

	bool createdLiveControlDock = false;
	bool createdChatDock = false;
	if (dockConfigured(g_plsYoutubeLiveControlUrl) && !g_liveControlDock) {
		auto *dock = new PLSYoutubeLiveControlDock();
		if (!obs_frontend_add_dock_by_id(kLiveControlDockId, trText("Youtube.Dock.LiveControl.Title").toUtf8().constData(), dock)) {
			PLS_ERROR(MODULE_PlatformService, "PLSYoutubeChannelDockManager: obs_frontend_add_dock_by_id(%s) failed", kLiveControlDockId);
			delete dock;
		} else {
			auto *dockWidget = qobject_cast<QDockWidget *>(dock->parentWidget());
			if (!dockWidget) {
				PLS_ERROR(MODULE_PlatformService, "PLSYoutubeChannelDockManager: OBS dock wrapper unavailable after registering %s", kLiveControlDockId);
				obs_frontend_remove_dock(kLiveControlDockId);
			} else {
				dockWidget->setAllowedAreas(Qt::AllDockWidgetAreas);
				dockWidget->setFloating(false);
				dockWidget->setVisible(false);
				dockWidget->installEventFilter(&g_dockEventFilter);
				g_liveControlDock = dock;
				createdLiveControlDock = true;
			}
		}
	}

	if (dockConfigured(g_plsYoutubeChatRemoteUrl) && !g_chatDock) {
		auto *dock = new PLSYoutubeChatDock();
		if (!obs_frontend_add_dock_by_id(kChatDockId, trText("Youtube.Dock.Chat.Title").toUtf8().constData(), dock)) {
			PLS_ERROR(MODULE_PlatformService, "PLSYoutubeChannelDockManager: obs_frontend_add_dock_by_id(%s) failed", kChatDockId);
			delete dock;
		} else {
			auto *dockWidget = qobject_cast<QDockWidget *>(dock->parentWidget());
			if (!dockWidget) {
				PLS_ERROR(MODULE_PlatformService, "PLSYoutubeChannelDockManager: OBS dock wrapper unavailable after registering %s", kChatDockId);
				obs_frontend_remove_dock(kChatDockId);
			} else {
				dockWidget->setVisible(false);
				dockWidget->setAllowedAreas(Qt::AllDockWidgetAreas);
				dockWidget->setFloating(true);
				dockWidget->setMinimumSize(kMinimumChatDockSize);
				dockWidget->resize(300, 600);
				if (auto *main = static_cast<QWidget *>(obs_frontend_get_main_window())) {
					const QPoint mainPosition = main->pos();
					const QSize mainSize = main->frameSize();
					dockWidget->move(mainPosition.x() + mainSize.width() - dockWidget->width() - 50, mainPosition.y() + 50);
				}
				dockWidget->installEventFilter(&g_dockEventFilter);
				g_chatDock = dock;
				createdChatDock = true;
			}
		}
	}

	if (!g_liveControlDock && !g_chatDock)
		return;

	if (shouldShowDockAfterCreation() && (createdLiveControlDock || createdChatDock)) {
		if (auto *liveDockWidget = createdLiveControlDock ? qobject_cast<QDockWidget *>(g_liveControlDock->parentWidget()) : nullptr)
			liveDockWidget->show();
		if (auto *chatDockWidget = createdChatDock ? qobject_cast<QDockWidget *>(g_chatDock->parentWidget()) : nullptr)
			chatDockWidget->show();
		pls_async_call_mt(qApp, [] {
			if (auto *mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window()))
				pls_bring_window_to_front(mainWindow->winId());
		});
	}
}

void PLSYoutubeChannelDockManager::updateUrl(bool force)
{
	pls_check_app_exiting();
	if (!pls::hasChannelView()) {
		destroyDocks();
		return;
	}
	if (!hasYouTubeChannels()) {
		destroyDocks();
		return;
	}

	if ((dockConfigured(g_plsYoutubeLiveControlUrl) && !g_liveControlDock) || (dockConfigured(g_plsYoutubeChatRemoteUrl) && !g_chatDock))
		PLSYoutubeChannelDockManager::createDocks();

	if (g_chatDock)
		g_chatDock->updateUrl(force);
}

void PLSYoutubeChannelDockManager::destroyDocks(bool clearCookies)
{
	if (g_teardownInProgress) {
		return;
	}
	resetCefInitialization();
	g_liveControlBrowserReady = false;
	g_chatBrowserReady = false;
	if (!g_liveControlDock && !g_chatDock) {
		return;
	}

	QScopedValueRollback<bool> teardownGuard(g_teardownInProgress, true);

	PLSYoutubeLiveControlDock *liveControlDock = g_liveControlDock;
	PLSYoutubeChatDock *chatDock = g_chatDock;
	g_liveControlDock = nullptr;
	g_chatDock = nullptr;

	PLS_INFO(MODULE_PlatformService, "PLSYoutubeChannelDockManager: destroy docks begin, live=%p, chat=%p", static_cast<void *>(liveControlDock), static_cast<void *>(chatDock));

	auto *liveDockWidget = liveControlDock ? qobject_cast<QDockWidget *>(liveControlDock->parentWidget()) : nullptr;
	auto *chatDockWidget = chatDock ? qobject_cast<QDockWidget *>(chatDock->parentWidget()) : nullptr;
	if (liveDockWidget)
		liveDockWidget->removeEventFilter(&g_dockEventFilter);
	if (chatDockWidget)
		chatDockWidget->removeEventFilter(&g_dockEventFilter);

	if (chatDock) {
		chatDock->shutdownBrowser();
		obs_frontend_remove_dock(kChatDockId);
	}
	if (liveControlDock) {
		liveControlDock->shutdownBrowser();
		obs_frontend_remove_dock(kLiveControlDockId);
	}

	if (g_cookieManager) {
		if (clearCookies && !g_cookieManager->DeleteCookies(std::string(), std::string()))
			PLS_WARN(MODULE_PlatformService, "PLSYoutubeChannelDockManager: failed to clear the dedicated cookie store during logout");
		g_cookieManager->FlushStore();
		delete g_cookieManager;
		g_cookieManager = nullptr;
	}
	PLS_INFO(MODULE_PlatformService, "PLSYoutubeChannelDockManager: destroy docks end");
}

namespace {

void onFrontendEvent(enum obs_frontend_event event, void *)
{
	if (event == OBS_FRONTEND_EVENT_EXIT)
		PLSYoutubeChannelDockManager::destroyDocks();
}

} // namespace

void PLSYoutubeChannelDockManager::registerLifecycleCallbacks()
{
	if (g_lifecycleCallbacksRegistered)
		return;
	g_lifecycleCallbacksRegistered = true;

	auto *eventBus = pls_event_bus();
	QObject::connect(eventBus, &pls::EventBus::dashboardUiLoadedChanged, eventBus, [](bool loaded) { updateUrl(); });
	obs_frontend_add_event_callback(onFrontendEvent, nullptr);
}

void PLSYoutubeChannelDockManager::unregisterLifecycleCallbacks()
{
	if (!g_lifecycleCallbacksRegistered)
		return;
	g_lifecycleCallbacksRegistered = false;

	obs_frontend_remove_event_callback(onFrontendEvent, nullptr);
}
