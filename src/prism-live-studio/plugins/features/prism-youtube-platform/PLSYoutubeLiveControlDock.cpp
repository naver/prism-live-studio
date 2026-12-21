/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSYoutubeLiveControlDock.h"
#include "YouTubeConfig.h"

#include "PLSAPICommon.h"

#include <InstanceManager.h>
#include <browser-panel.hpp>
#include <liblog.h>
#include <obs-module.h>

#include <QEvent>
#include <QUrl>
#include <QVBoxLayout>
#include <libprism.h>

PLSYoutubeLiveControlDock::PLSYoutubeLiveControlDock(QWidget *parent) : QWidget(parent)
{
	resize(580, 500);
	setMinimumSize(400, 300);
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
}

PLSYoutubeLiveControlDock::~PLSYoutubeLiveControlDock()
{
	if (m_cefWidget) {
		PLS_WARN(MODULE_PlatformService, "PLSYoutubeLiveControlDock: destroyed without browser pre-shutdown, dock=%p, cef=%p", static_cast<void *>(this), static_cast<void *>(m_cefWidget));
	}
}

QString PLSYoutubeLiveControlDock::buildUrl() const
{
	QString emptyUrl = QStringLiteral("about:blank");
	const auto platform = pls_query_instance<pls::ILivePlatform>(pls::IID::LivePlatform, pls::PlatformId::YouTube);
	if (!platform)
		return emptyUrl;

	const auto channels = platform->getChannels();
	if (channels.isEmpty())
		return emptyUrl;

	const QString channelId = channels.first()->id();
	if (channelId.isEmpty())
		return emptyUrl;

	const QString url = youtube::configured() ? pls::platform_url::expanded(g_plsYoutubeLiveControlUrl, channelId) : QString{};
	return url.isEmpty() ? emptyUrl : url;
}

bool PLSYoutubeLiveControlDock::initBrowser(QCef *cef, QCefCookieManager *cookieManager)
{
	if (m_shuttingDown) {
		PLS_WARN(MODULE_PlatformService, "PLSYoutubeLiveControlDock: ignored browser initialization during shutdown, dock=%p", static_cast<void *>(this));
		return false;
	}

	const QString url = buildUrl();
	if (m_cefWidget) {
		m_cefWidget->setURL(url.toStdString());
		return true;
	}

	if (!cef || !cookieManager) {
		PLS_WARN(MODULE_PlatformService, "PLSYoutubeLiveControlDock: cannot create browser because shared CEF or cookie manager is unavailable, dock=%p, cef=%p, cookieManager=%p",
			 static_cast<void *>(this), static_cast<void *>(cef), static_cast<void *>(cookieManager));
		return false;
	}

	QCefWidget *widget = cef->create_widget(this, url.toStdString(), cookieManager);
	if (!widget) {
		PLS_WARN(MODULE_PlatformService, "PLSYoutubeLiveControlDock: create_widget() returned null, dock=%p", static_cast<void *>(this));
		return false;
	}

	m_cefWidget = widget;
	layout()->addWidget(m_cefWidget);
	return true;
}

void PLSYoutubeLiveControlDock::shutdownBrowser()
{
	if (m_shuttingDown) {
		return;
	}
	m_shuttingDown = true;

	QCefWidget *cefWidget = m_cefWidget;
	m_cefWidget = nullptr;
	if (!cefWidget) {
		PLS_INFO(MODULE_PlatformService, "PLSYoutubeLiveControlDock: browser pre-shutdown skipped, dock=%p, cef=null", static_cast<void *>(this));
		return;
	}

	PLS_INFO(MODULE_PlatformService, "PLSYoutubeLiveControlDock: browser pre-shutdown begin, dock=%p, cef=%p", static_cast<void *>(this), static_cast<void *>(cefWidget));
	cefWidget->closeBrowser();
	PLS_INFO(MODULE_PlatformService, "PLSYoutubeLiveControlDock: browser pre-shutdown end, dock=%p, cef=%p", static_cast<void *>(this), static_cast<void *>(cefWidget));
}

void PLSYoutubeLiveControlDock::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	if (m_cefWidget) {
		m_cefWidget->show();
	}
}
