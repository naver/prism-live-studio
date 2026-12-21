/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "KickLoginDialog.h"
#include "KickLocalizedText.h"

#include <PLSBrowserPanel.h>
#include <browser-panel.hpp>

#include <QApplication>
#include <QEventLoop>
#include <QDialogButtonBox>
#include <QMetaObject>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <libutils-api.h>
#include <libprism.h>

#include <list>
#include <memory>
#include <utility>

namespace {
using kick::moduleText;
constexpr auto kCookieStoragePath = "Kick";
constexpr int kCefInitTimeoutMs = 5000;
constexpr int kCookieClearTimeoutMs = 10000;
QCefCookieManager *g_kickCookieManager = nullptr;

bool isCallbackUrl(const QUrl &currentUrl, const QUrl &callbackUrl)
{
	const auto normalizedPath = [](const QUrl &url) { return url.path().isEmpty() ? QStringLiteral("/") : url.path(); };
	if (!currentUrl.isValid() || !callbackUrl.isValid() || !currentUrl.userInfo().isEmpty() || currentUrl.hasFragment() ||
	    currentUrl.scheme().compare(callbackUrl.scheme(), Qt::CaseInsensitive) != 0 || currentUrl.host().compare(callbackUrl.host(), Qt::CaseInsensitive) != 0 ||
	    currentUrl.port() != callbackUrl.port() || normalizedPath(currentUrl) != normalizedPath(callbackUrl))
		return false;
	const QUrlQuery actual(currentUrl);
	const QUrlQuery registered(callbackUrl);
	for (const auto &item : registered.queryItems()) {
		if (actual.allQueryItemValues(item.first) != registered.allQueryItemValues(item.first))
			return false;
	}
	return true;
}
} // namespace

KickLoginDialog::KickLoginDialog(QWidget *parent, const QUrl &loginUrl, const QUrl &callbackUrl, const QString &state, Completion completion)
	: QDialog(parent), m_completion(std::move(completion)), m_loginUrl(loginUrl), m_callbackUrl(callbackUrl), m_state(state)
{
	setWindowTitle(QStringLiteral("KICK Login"));
	setMinimumSize(400, 400);
	resize(800, 600);
	setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);
}

KickLoginDialog::~KickLoginDialog()
{
	if (m_initialized && !pls_is_app_exiting())
		finishCanceled();
	if (m_browser) {
		m_browser->closeBrowser();
		delete m_browser;
		m_browser = nullptr;
	}
	delete m_cef;
	m_cef = nullptr;
}

bool KickLoginDialog::init()
{
	if (!m_loginUrl.isValid() || m_loginUrl.scheme().compare(QStringLiteral("https"), Qt::CaseInsensitive) != 0 || !m_callbackUrl.isValid())
		return false;

	QPointer<KickLoginDialog> guard(this);
	m_cef = obs_browser_init_panel();
	if (!m_cef || !waitForCefInit(m_cef))
		return false;
	if (!guard)
		return false;

	if (!g_kickCookieManager)
		g_kickCookieManager = m_cef->create_cookie_manager(kCookieStoragePath, true);
	m_cookieManager = g_kickCookieManager;
	if (!m_cookieManager || !clearCookies())
		return false;
	if (!guard)
		return false;

	m_browser = m_cef->create_widget(this, m_loginUrl.toString(QUrl::FullyEncoded).toStdString(), m_cookieManager);
	if (!m_browser)
		return false;

	connect(m_browser, &QCefWidget::urlChanged, this, &KickLoginDialog::inspectUrl);
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->addWidget(m_browser, 1);
	m_initialized = true;
	return true;
}

void KickLoginDialog::reject()
{
	QPointer<KickLoginDialog> guard(this);
	finishCanceled();
	if (guard)
		QDialog::reject();
}

void KickLoginDialog::completeLogin()
{
	if (m_finished)
		return;
	m_finished = true;
	QDialog::accept();
}

void KickLoginDialog::showRetryableLoginError(const QString &message)
{
	if (m_finished || m_errorAlertShowing)
		return;
	m_errorAlertShowing = true;
	QPointer<KickLoginDialog> guard(this);
	QTimer::singleShot(0, this, [guard, message] {
		if (!guard)
			return;
		pls_alert_view_with_parent_destroy_guard(guard, moduleText("Kick.Login.PermissionAlertTitle", "Alert"), message,
							      {{QDialogButtonBox::Ok, moduleText("Kick.Login.PermissionAlertConfirm", "OK")}}, QDialogButtonBox::Ok);
		if (!guard)
			return;
		guard->m_errorAlertShowing = false;
		guard->restartLoginAttempt();
	});
}

void KickLoginDialog::restartLoginAttempt()
{
	if (m_finished)
		return;
	m_codeReceived = false;
	if (m_browser)
		m_browser->setURL(m_loginUrl.toString(QUrl::FullyEncoded).toStdString());
}

bool KickLoginDialog::waitForCefInit(QCef *cef)
{
	if (!cef)
		return false;
	if (cef->initialized())
		return true;

	cef->init_browser();
	QEventLoop loop;
	QTimer pollTimer;
	QTimer timeoutTimer;
	QPointer<KickLoginDialog> guard(this);
	timeoutTimer.setSingleShot(true);
	QObject::connect(this, &QObject::destroyed, &loop, &QEventLoop::quit);
	QObject::connect(&pollTimer, &QTimer::timeout, &loop, [&loop, cef, guard]() {
		if (!guard) {
			loop.quit();
			return;
		}
		if (cef->initialized())
			loop.quit();
	});
	QObject::connect(&timeoutTimer, &QTimer::timeout, &loop, &QEventLoop::quit);
	pollTimer.start(20);
	timeoutTimer.start(kCefInitTimeoutMs);
	loop.exec();
	return guard && cef->initialized();
}

bool KickLoginDialog::clearCookies()
{
	QCefCookieManager *const cookieManager = m_cookieManager;
	QPointer<KickLoginDialog> guard(this);
	const bool deleted = cookieManager->DeleteCookies(std::string(), std::string());
	if (!deleted)
		return false;

	auto *extendedManager = dynamic_cast<PLSQCefCookieManager *>(cookieManager);
	if (!extendedManager) {
		cookieManager->FlushStore();
		return true;
	}

	struct CookieClearState {
		QPointer<QEventLoop> eventLoop;
		bool completed = false;
		bool empty = false;
	};
	auto state = std::make_shared<CookieClearState>();
	QEventLoop eventLoop;
	QTimer timeoutTimer;
	timeoutTimer.setSingleShot(true);
	state->eventLoop = &eventLoop;
	QObject::connect(&timeoutTimer, &QTimer::timeout, &eventLoop, &QEventLoop::quit);
	QObject::connect(this, &QObject::destroyed, &eventLoop, &QEventLoop::quit);
	extendedManager->ReadAllCookies([state](const std::list<PLSQCefCookieManager::Cookie> &cookies) {
		auto complete = [state, empty = cookies.empty()] {
			state->completed = true;
			state->empty = empty;
			if (state->eventLoop)
				state->eventLoop->quit();
		};
		if (qApp && QThread::currentThread() != qApp->thread())
			QMetaObject::invokeMethod(qApp, std::move(complete), Qt::QueuedConnection);
		else
			complete();
	});
	if (!state->completed) {
		timeoutTimer.start(kCookieClearTimeoutMs);
		eventLoop.exec();
	}
	state->eventLoop = nullptr;
	if (!guard)
		return false;
	cookieManager->FlushStore();
	return state->completed && state->empty;
}

void KickLoginDialog::inspectUrl(const QString &url)
{
	const QUrl callbackUrl(url);
	if (!isCallbackUrl(callbackUrl, m_callbackUrl))
		return;

	QUrlQuery query(callbackUrl.query());
	if (query.allQueryItemValues(QStringLiteral("state")) != QStringList{m_state} || query.allQueryItemValues(QStringLiteral("code")).size() > 1 ||
	    (query.hasQueryItem(QStringLiteral("code")) && query.hasQueryItem(QStringLiteral("error")))) {
		QPointer<KickLoginDialog> guard(this);
		finishWithError(QStringLiteral("KICK login state validation failed."));
		if (guard)
			QDialog::reject();
		return;
	}

	const QString code = query.queryItemValue(QStringLiteral("code"));
	if (code.isEmpty()) {
		if (query.queryItemValue(QStringLiteral("error")).compare(QStringLiteral("access_denied"), Qt::CaseInsensitive) == 0) {
			QPointer<KickLoginDialog> guard(this);
			finishCanceled();
			if (guard)
				QDialog::reject();
			return;
		}
		showRetryableLoginError(moduleText("Kick.Login.Failed", "Failed to log in to KICK. Please try again."));
		return;
	}
	if (m_codeReceived || m_finished)
		return;
	m_codeReceived = true;
	if (m_completion)
		m_completion(true, false, code, {});
}

void KickLoginDialog::finish(bool canceled, const QString &errorMessage)
{
	if (m_finished)
		return;
	m_finished = true;
	if (m_completion)
		m_completion(false, canceled, {}, errorMessage);
}

void KickLoginDialog::finishCanceled()
{
	finish(true);
}

void KickLoginDialog::finishWithError(const QString &errorMessage)
{
	finish(false, errorMessage);
}

void destroyKickCookieManager()
{
	if (!g_kickCookieManager)
		return;
	g_kickCookieManager->FlushStore();
	delete g_kickCookieManager;
	g_kickCookieManager = nullptr;
}
