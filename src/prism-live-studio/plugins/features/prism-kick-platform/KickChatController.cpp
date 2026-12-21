/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "KickChatController.h"

#include <PLSBrowserPanel.h>
#include <browser-panel.hpp>

#include <QApplication>
#include <QCloseEvent>
#include <QDockWidget>
#include <QEvent>
#include <QMainWindow>
#include <QScreen>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <pls-net-url.hpp>
#include <QVBoxLayout>

#include <EventBus.h>
#include <IChannelDashboard.h>
#include <InstanceManager.h>
#include <liblog.h>
#include <libutils-api.h>
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <pls-shared-values.h>

namespace {
constexpr const char *kModuleName = "KickChatController";
constexpr const char *kDockId = "prismKickChatDock";
constexpr int kDefaultDockWidth = 300;
constexpr int kDefaultDockHeight = 600;
constexpr int kMinimumDockWidth = 152;
constexpr int kMinimumDockHeight = 114;
constexpr int kDefaultDockRightMargin = 50;
constexpr int kDefaultDockTopMargin = 50;
constexpr int kCefPollIntervalMs = 500;
constexpr int kCefPollSlowIntervalMs = 1000;
constexpr int kCefPollFastAttempts = 40;
constexpr int kCefPollMaxAttempts = 120;
constexpr QEvent::Type kObsDockContentCloseEvent = static_cast<QEvent::Type>(QEvent::User + QEvent::Close);

bool shouldShowDockAfterCreation()
{
	const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard);
	return dashboard && dashboard->isReady();
}

bool hasChannelView()
{
	return pls::hasChannelView();
}
}

KickChatController::KickChatController(QObject *parent) : QObject(parent)
{
	if (const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard))
		m_dashboardUiLoaded = dashboard->isUiLoaded();
	connect(pls_event_bus(), &pls::EventBus::dashboardUiLoadedChanged, this, &KickChatController::handleDashboardUiLoadedChanged);
	connect(pls_event_bus(), &pls::EventBus::platformConnectionChanged, this, &KickChatController::handlePlatformConnectionChanged);
}

KickChatController::~KickChatController()
{
	m_requestedLogin.clear();
	destroyDock();
}

bool KickChatController::show(const QString &login)
{
	if (pls::platform_url::expanded(CHANNEL_KICK_CHAT_URL, login).isEmpty())
		return false;
	if (qApp && QThread::currentThread() != qApp->thread()) {
		pls_async_call(this, [this, login] { show(login); });
		return true;
	}
	if (!hasChannelView()) {
		m_requestedLogin = login;
		destroyDock();
		return true;
	}
	if (m_dock && m_dockRegistered && m_activeLogin == login) {
		if (shouldShowDockAfterCreation())
			m_dock->show();
		return true;
	}
	if (m_dockRegistered && m_requestedLogin == login)
		return true;

	m_requestedLogin = login;
	if (m_removing) {
		m_reconcilePending = true;
		return true;
	}
	if (!m_dashboardUiLoaded) {
		destroyDock();
		return true;
	}
	startRequestedChat();
	return true;
}

bool KickChatController::startRequestedChat()
{
	if (!hasChannelView()) {
		destroyDock();
		return true;
	}
	if (!m_dashboardUiLoaded || m_requestedLogin.isEmpty())
		return true;
	if (m_removing) {
		m_reconcilePending = true;
		return true;
	}
	if (m_dock && m_dockRegistered && m_activeLogin == m_requestedLogin) {
		if (shouldShowDockAfterCreation())
			m_dock->show();
		return true;
	}
	if (m_dockRegistered && m_activeLogin == m_requestedLogin)
		return true;

	destroyDock();
	if (!m_dashboardUiLoaded || m_requestedLogin.isEmpty())
		return true;
	const QString login = m_requestedLogin;
	const quint64 generation = ++m_generation;
	if (createDock(login, generation))
		return true;
	PLS_WARN(kModuleName, "KICK Chat Dock registration failed; retaining the request for a later reconcile");
	destroyDock();
	return false;
}

bool KickChatController::createDock(const QString &login, quint64 generation)
{
	if (generation != m_generation || login != m_requestedLogin || !m_dashboardUiLoaded || !hasChannelView())
		return false;

	QWidget *mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	auto *content = new QWidget(mainWindow);
	content->setObjectName(QString::fromUtf8(kDockId));
	auto *layout = new QVBoxLayout(content);
	layout->setContentsMargins(0, 0, 0, 0);

	if (!obs_frontend_add_dock_by_id(kDockId, obs_module_text("Kick.Chat"), content)) {
		content->deleteLater();
		return false;
	}

	m_content = content;
	m_content->installEventFilter(this);
	m_dockRegistered = true;
	auto *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	auto *dock = qobject_cast<QDockWidget *>(content->parentWidget());
	if (!dock && main)
		dock = main->findChild<QDockWidget *>(QString::fromUtf8(kDockId));
	if (!main || !dock || dock->objectName() != QString::fromUtf8(kDockId)) {
		PLS_WARN(kModuleName, "KICK Chat Dock registered without an accessible wrapper");
		return false;
	}
	m_dock = dock;
	m_dock->setVisible(false);
	if (m_dock)
		m_dock->installEventFilter(this);
	applyDockState(main, dock);
	m_activeLogin = login;
	if (shouldShowDockAfterCreation())
		m_dock->show();
	PLS_INFO(kModuleName, "KICK Chat Dock registered");
	return true;
}

void KickChatController::ensureBrowserCreated()
{
	pls_check_app_exiting();
	if (m_removing || !m_content || !m_dock || !m_dock->isVisible() || m_browser || m_browserInitInProgress || m_activeLogin != m_requestedLogin)
		return;

	m_browserInitInProgress = true;
	if (!m_cef)
		m_cef = obs_browser_init_panel();
	if (!m_cef) {
		PLS_WARN(kModuleName, "KICK browser initialization is unavailable");
		m_browserInitInProgress = false;
		return;
	}
	if (!m_cef->initialized())
		m_cef->init_browser();
	if (m_cef->initialized()) {
		createBrowser();
		m_browserInitInProgress = false;
		return;
	}

	const quint64 generation = m_generation;
	m_cefPollAttempts = 0;
	auto *timer = new QTimer(this);
	m_cefInitTimer = timer;
	timer->setInterval(kCefPollIntervalMs);
	connect(timer, &QTimer::timeout, this, [this, generation, timer] {
		if (pls_is_app_exiting() || generation != m_generation || m_removing || !m_dock || !m_dock->isVisible() || !m_content) {
			stopCefInitialization();
			return;
		}
		if (!m_cef || !m_cef->initialized()) {
			++m_cefPollAttempts;
			if (m_cefPollAttempts == kCefPollFastAttempts)
				timer->setInterval(kCefPollSlowIntervalMs);
			if (m_cefPollAttempts >= kCefPollMaxAttempts) {
				PLS_WARN(kModuleName, "KICK Chat CEF timed out after %d polls; hide and show the Dock to retry", m_cefPollAttempts);
				stopCefInitialization();
			}
			return;
		}
		createBrowser();
		stopCefInitialization();
	});
	timer->start();
}

void KickChatController::createBrowser()
{
	pls_check_app_exiting();
	if (!m_content || !m_dock || !m_dock->isVisible() || m_activeLogin != m_requestedLogin || !m_cef || !m_cef->initialized())
		return;

	auto *extendedCef = dynamic_cast<PLSQCef *>(m_cef);
	if (!extendedCef) {
		PLS_WARN(kModuleName, "KICK browser panel is unavailable");
		return;
	}
	const QString chatUrl = pls::platform_url::expanded(CHANNEL_KICK_CHAT_URL, m_activeLogin);
	if (chatUrl.isEmpty()) {
		PLS_WARN(kModuleName, "KICK chat endpoint is not configured");
		return;
	}
	m_cookieManager = m_cef->create_cookie_manager("Kick", true);
	auto *browser = extendedCef->create_widget(m_content, chatUrl.toStdString(), "", m_cookieManager);
	if (!browser) {
		PLS_WARN(kModuleName, "KICK browser content is unavailable; showing an empty Chat Dock");
		if (m_cookieManager)
			m_cookieManager->FlushStore();
		delete m_cookieManager;
		m_cookieManager = nullptr;
		return;
	}
	if (auto *layout = m_content->layout())
		layout->addWidget(browser);
	browser->allowAllPopups(false);
	m_browser = browser;
	m_browser->installEventFilter(this);
	PLS_INFO(kModuleName, "KICK chat browser created after Dock became visible");
}

void KickChatController::stopCefInitialization()
{
	if (m_cefInitTimer) {
		m_cefInitTimer->stop();
		m_cefInitTimer->deleteLater();
		m_cefInitTimer.clear();
	}
	m_cefPollAttempts = 0;
	m_browserInitInProgress = false;
}

void KickChatController::handleDashboardUiLoadedChanged(bool loaded)
{
	Q_ASSERT(!qApp || QThread::currentThread() == qApp->thread());
	m_dashboardUiLoaded = loaded;
	if (m_removing) {
		m_reconcilePending = true;
		return;
	}
	if (!loaded) {
		destroyDock();
		return;
	}
	reconcileDock();
}

void KickChatController::handlePlatformConnectionChanged(pls::PlatformId platformId, bool connected)
{
	Q_ASSERT(!qApp || QThread::currentThread() == qApp->thread());
	if (platformId != pls::PlatformId::Kick)
		return;
	if (connected)
		reconcileDock();
	else
		remove();
}

void KickChatController::reconcileDock()
{
	Q_ASSERT(!qApp || QThread::currentThread() == qApp->thread());
	if (m_removing) {
		m_reconcilePending = true;
		return;
	}
	if (!m_dashboardUiLoaded || m_requestedLogin.isEmpty()) {
		destroyDock();
		return;
	}
	startRequestedChat();
}

void KickChatController::remove()
{
	Q_ASSERT(!qApp || QThread::currentThread() == qApp->thread());
	m_requestedLogin.clear();
	m_activeLogin.clear();
	if (m_removing) {
		m_reconcilePending = true;
		return;
	}
	destroyDock();
}

void KickChatController::destroyDock()
{
	Q_ASSERT(!qApp || QThread::currentThread() == qApp->thread());
	if (m_removing) {
		m_reconcilePending = true;
		return;
	}
	const bool hasDockResources = m_dock || m_content || m_browser || m_dockRegistered || m_cookieManager || m_cef || m_cefInitTimer;
	if (!hasDockResources) {
		m_activeLogin.clear();
		return;
	}

	m_removing = true;
	++m_generation;
	stopCefInitialization();
	QPointer<QCefWidget> browser = m_browser;
	QPointer<QWidget> content = m_content;
	QCefCookieManager *cookieManager = m_cookieManager;
	QCef *cef = m_cef;
	const bool dockRegistered = m_dockRegistered;
	if (m_dock)
		m_dock->removeEventFilter(this);
	if (browser)
		browser->removeEventFilter(this);
	if (content)
		content->removeEventFilter(this);
	m_dock.clear();
	m_content.clear();
	m_browser.clear();
	m_cookieManager = nullptr;
	m_dockRegistered = false;
	m_activeLogin.clear();
	m_cef = nullptr;

	if (browser)
		browser->closeBrowser();
	if (dockRegistered)
		obs_frontend_remove_dock(kDockId);
	else if (content)
		content->deleteLater();
	if (cookieManager) {
		cookieManager->FlushStore();
		delete cookieManager;
	}
	delete cef;
	m_removing = false;

	if (m_reconcilePending) {
		m_reconcilePending = false;
		pls_async_call(this, [this] { reconcileDock(); });
	}
}

void KickChatController::applyDockState(QMainWindow *main, QDockWidget *dock)
{
	dock->setAllowedAreas(Qt::AllDockWidgetAreas);
	dock->setFloating(true);
	dock->setMinimumSize(kMinimumDockWidth, kMinimumDockHeight);
	dock->resize(kDefaultDockWidth, kDefaultDockHeight);

	if (main) {
		const QRect mainGeometry = main->frameGeometry();
		const QPoint desiredTopLeft(mainGeometry.left() + mainGeometry.width() - dock->width() - kDefaultDockRightMargin, mainGeometry.top() + kDefaultDockTopMargin);
		QScreen *screen = QApplication::screenAt(desiredTopLeft);
		if (!screen)
			screen = main->screen();
		if (screen) {
			const QRect available = screen->availableGeometry();
			const int maxX = qMax(available.left(), available.right() - dock->width() + 1);
			const int maxY = qMax(available.top(), available.bottom() - dock->height() + 1);
			dock->move(qBound(available.left(), desiredTopLeft.x(), maxX), qBound(available.top(), desiredTopLeft.y(), maxY));
		}
	}
}

bool KickChatController::isVisible() const
{
	return m_dock && m_dock->isVisible();
}

bool KickChatController::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == m_dock && event && event->type() == QEvent::Close && !m_removing) {
		static_cast<QCloseEvent *>(event)->ignore();
		m_dock->hide();
		return true;
	}
	// OBS sends this private close notification to the dock content. Keep the
	// browser alive so the Docks menu can show the same chat session again.
	if (!m_removing && (watched == m_content.data() || watched == m_browser.data()) && event && event->type() == kObsDockContentCloseEvent)
		return true;
	if (watched == m_dock && event && event->type() == QEvent::Show) {
		// OBS blocks dock signals when toggling visibility from the Docks menu.
		pls_async_call_mt(this, [this] { ensureBrowserCreated(); });
	}
	if (watched == m_dock && event && event->type() == QEvent::Hide && !m_browser)
		stopCefInitialization();
	return QObject::eventFilter(watched, event);
}
