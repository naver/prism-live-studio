/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSYoutubeChatDock.h"
#include "YouTubeConfig.h"

#include "PLSAPICommon.h"

#include <browser-panel.hpp>
#include <liblog.h>
#include <libutils-api.h>
#include <obs-module.h>
#include <pls-net-url.hpp>

#include <QEvent>
#include <QFileInfo>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <libprism.h>
#include <YouTubePlatform.h>

namespace {
constexpr auto kChatPlaceholderRelPath = "resources/web/youtube-chat-placeholder.html";
constexpr QEvent::Type kObsDockContentCloseEvent = static_cast<QEvent::Type>(QEvent::User + QEvent::Close);
}

PLSYoutubeChatDock::PLSYoutubeChatDock(QWidget *parent) : QWidget(parent)
{
	resize(300, 600);
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);

	char *rawPath = obs_module_file(kChatPlaceholderRelPath);
	const QString path = QString::fromUtf8(rawPath);
	bfree(rawPath);
	if (path.isEmpty()) {
		PLS_WARN(MODULE_PlatformService, "PLSYoutubeChatDock: obs_module_file(%s) returned null", kChatPlaceholderRelPath);
		return;
	}

	const QString absolutePath = QFileInfo(path).absoluteFilePath();
	QUrl url = QUrl::fromLocalFile(absolutePath);
	QUrlQuery query;
	query.addQueryItem(QStringLiteral("lang"), pls_get_current_language_short_str());
	query.addQueryItem(QStringLiteral("disableScale"), QStringLiteral("1"));
	url.setQuery(query);

	m_placeholderUrl = url.toString(QUrl::FullyEncoded);
}

PLSYoutubeChatDock::~PLSYoutubeChatDock()
{
	if (m_cefWidget) {
		PLS_WARN(MODULE_PlatformService, "PLSYoutubeChatDock: destroyed without browser pre-shutdown, dock=%p, cef=%p", static_cast<void *>(this), static_cast<void *>(m_cefWidget));
	}
}
void PLSYoutubeChatDock::updateUrl(bool force)
{
	auto newUrl = getUrl();
	if (newUrl == m_currentUrl && !force) {
		return;
	}
	if (m_shuttingDown || newUrl.isEmpty()) {
		return;
	}
	m_currentUrl = newUrl;
	if (m_cefWidget) {
		m_cefWidget->setURL(newUrl.toStdString());
	}
}

QString PLSYoutubeChatDock::getUrl()
{
	auto platform = pls_query_instance<pls::ILivePlatform>(pls::IID::LivePlatform, pls::PlatformId::YouTube);
	auto youtube = std::dynamic_pointer_cast<YouTubePlatform>(platform);
	if (!youtube || youtube->getSelectID().isEmpty()) {
		return m_placeholderUrl;
	}
	auto selectID = youtube->getSelectID();

	const QString url = ::youtube::configured() ? pls::platform_url::expanded(g_plsYoutubeChatRemoteUrl, selectID) : QString{};
	return url.isEmpty() ? m_placeholderUrl : url;
}

bool PLSYoutubeChatDock::initBrowser(QCef *cef, QCefCookieManager *cookieManager)
{
	if (m_shuttingDown)
		return false;

	if (m_cefWidget) {
		updateUrl(false);
		return true;
	}

	if (!cef || !cookieManager) {
		PLS_WARN(MODULE_PlatformService, "PLSYoutubeChatDock: cannot create browser because shared CEF or cookie manager is unavailable, dock=%p, cef=%p, cookieManager=%p",
			 static_cast<void *>(this), static_cast<void *>(cef), static_cast<void *>(cookieManager));
		return false;
	}
	auto url = getUrl();
	m_currentUrl = url;
	QCefWidget *widget = cef->create_widget(this, url.toStdString(), cookieManager);
	if (!widget) {
		PLS_WARN(MODULE_PlatformService, "PLSYoutubeChatDock: create_widget() returned null, dock=%p", static_cast<void *>(this));
		return false;
	}

	m_cefWidget = widget;
	layout()->addWidget(m_cefWidget);
	return true;
}

void PLSYoutubeChatDock::shutdownBrowser()
{
	if (m_shuttingDown) {
		return;
	}
	m_shuttingDown = true;
	m_currentUrl = {};

	QCefWidget *cefWidget = m_cefWidget;
	m_cefWidget = nullptr;
	if (!cefWidget) {
		PLS_INFO(MODULE_PlatformService, "PLSYoutubeChatDock: browser pre-shutdown skipped, dock=%p, cef=null", static_cast<void *>(this));
		return;
	}

	PLS_INFO(MODULE_PlatformService, "PLSYoutubeChatDock: browser pre-shutdown begin, dock=%p, cef=%p", static_cast<void *>(this), static_cast<void *>(cefWidget));
	cefWidget->closeBrowser();
	PLS_INFO(MODULE_PlatformService, "PLSYoutubeChatDock: browser pre-shutdown end, dock=%p, cef=%p", static_cast<void *>(this), static_cast<void *>(cefWidget));
}

void PLSYoutubeChatDock::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	if (m_cefWidget) {
		m_cefWidget->show();
	}
}
