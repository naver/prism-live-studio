/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "TwitchChatController.h"
#include "TwitchConfig.h"

#include <PLSBrowserPanel.h>
#include <browser-panel.hpp>

#include <QApplication>
#include <QCloseEvent>
#include <QDockWidget>
#include <QEvent>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMainWindow>
#include <QScreen>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <EventBus.h>
#include <IChannelDashboard.h>
#include <InstanceManager.h>
#include <liblog.h>
#include <libutils-api.h>
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <pls-net-url.hpp>
#include <pls-shared-values.h>

namespace {
constexpr const char *kModuleName = "TwitchChatController";
constexpr const char *kDockId = "prismTwitchChatDock";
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

QString readModuleFile(const char *relativePath)
{
	char *path = obs_module_file(relativePath);
	if (!path)
		return {};
	QFile file(QString::fromUtf8(path));
	bfree(path);
	if (!file.open(QIODevice::ReadOnly))
		return {};
	return QString::fromUtf8(file.readAll());
}

QString javascriptString(const QString &value)
{
	QJsonArray array;
	array.append(value);
	const QByteArray encoded = QJsonDocument(array).toJson(QJsonDocument::Compact);
	return QString::fromUtf8(encoded.mid(1, encoded.size() - 2));
}

bool shouldShowDockAfterCreation()
{
	const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard);
	return dashboard && dashboard->isReady();
}
}

TwitchChatController::TwitchChatController(QObject *parent) : QObject(parent)
{
	if (const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard))
		m_dashboardUiLoaded = dashboard->isUiLoaded();
	connect(pls_event_bus(), &pls::EventBus::dashboardUiLoadedChanged, this, &TwitchChatController::handleDashboardUiLoadedChanged);
	connect(pls_event_bus(), &pls::EventBus::platformConnectionChanged, this, &TwitchChatController::handlePlatformConnectionChanged);
}

TwitchChatController::~TwitchChatController()
{
	m_requestedLogin.clear();
	destroyDock();
}

bool TwitchChatController::show(const QString &login)
{
	if (!twitch::configured() || pls::platform_url::expanded(g_plsTwitchChatUrl, login).isEmpty())
		return false;
	if (qApp && QThread::currentThread() != qApp->thread()) {
		pls_async_call(this, [this, login] { show(login); });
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

bool TwitchChatController::startRequestedChat()
{
	if (!m_dashboardUiLoaded || m_requestedLogin.isEmpty())
		return true;
	if (!twitch::configured() || pls::platform_url::expanded(g_plsTwitchChatUrl, m_requestedLogin).isEmpty()) {
		destroyDock();
		return false;
	}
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
	PLS_WARN(kModuleName, "Twitch Chat Dock registration failed; retaining the request for a later reconcile");
	destroyDock();
	return false;
}

bool TwitchChatController::createDock(const QString &login, quint64 generation)
{
	if (!twitch::configured() || pls::platform_url::expanded(g_plsTwitchChatUrl, login).isEmpty() || generation != m_generation || login != m_requestedLogin || !m_dashboardUiLoaded)
		return false;

	QWidget *mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	auto *content = new QWidget(mainWindow);
	content->setObjectName(QString::fromUtf8(kDockId));
	auto *layout = new QVBoxLayout(content);
	layout->setContentsMargins(0, 0, 0, 0);

	if (!obs_frontend_add_dock_by_id(kDockId, obs_module_text("Twitch.Chat"), content)) {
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
		PLS_WARN(kModuleName, "Twitch Chat Dock registered without an accessible wrapper");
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
	PLS_INFO(kModuleName, "Twitch Chat Dock registered");
	return true;
}

void TwitchChatController::ensureBrowserCreated()
{
	if (!twitch::configured() || pls::platform_url::expanded(g_plsTwitchChatUrl, m_activeLogin).isEmpty())
		return;
	pls_check_app_exiting();
	if (m_removing || !m_content || !m_dock || !m_dock->isVisible() || m_browser || m_browserInitInProgress || m_activeLogin != m_requestedLogin)
		return;

	m_browserInitInProgress = true;
	if (!m_cef)
		m_cef = obs_browser_init_panel();
	if (!m_cef) {
		PLS_WARN(kModuleName, "Twitch browser initialization is unavailable");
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
				PLS_WARN(kModuleName, "Twitch Chat CEF timed out after %d polls; hide and show the Dock to retry", m_cefPollAttempts);
				stopCefInitialization();
			}
			return;
		}
		createBrowser();
		stopCefInitialization();
	});
	timer->start();
}

void TwitchChatController::createBrowser()
{
	const QString url = twitch::configured() ? pls::platform_url::expanded(g_plsTwitchChatUrl, m_activeLogin) : QString{};
	if (url.isEmpty())
		return;
	pls_check_app_exiting();
	if (!m_content || !m_dock || !m_dock->isVisible() || m_activeLogin != m_requestedLogin || !m_cef || !m_cef->initialized())
		return;

	auto *extendedCef = dynamic_cast<PLSQCef *>(m_cef);
	if (!extendedCef) {
		PLS_WARN(kModuleName, "Twitch browser panel is unavailable");
		return;
	}
	m_cookieManager = m_cef->create_cookie_manager("Twitch", true);
	auto *browser = extendedCef->create_widget(m_content, url.toStdString(), "", m_cookieManager);
	if (!browser) {
		PLS_WARN(kModuleName, "Twitch browser content is unavailable; showing an empty Chat Dock");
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
	PLS_INFO(kModuleName, "Twitch chat browser created after Dock became visible");
}

void TwitchChatController::stopCefInitialization()
{
	if (m_cefInitTimer) {
		m_cefInitTimer->stop();
		m_cefInitTimer->deleteLater();
		m_cefInitTimer.clear();
	}
	m_cefPollAttempts = 0;
	m_browserInitInProgress = false;
}

void TwitchChatController::handleDashboardUiLoadedChanged(bool loaded)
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

void TwitchChatController::handlePlatformConnectionChanged(pls::PlatformId platformId, bool connected)
{
	Q_ASSERT(!qApp || QThread::currentThread() == qApp->thread());
	if (platformId != pls::PlatformId::Twitch)
		return;
	if (connected)
		reconcileDock();
	else
		remove();
}

void TwitchChatController::reconcileDock()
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

void TwitchChatController::remove()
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

void TwitchChatController::destroyDock()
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

void TwitchChatController::applyDockState(QMainWindow *main, QDockWidget *dock)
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

bool TwitchChatController::isVisible() const
{
	return m_dock && m_dock->isVisible();
}

bool TwitchChatController::eventFilter(QObject *watched, QEvent *event)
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
