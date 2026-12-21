/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "pls-browser-ext.h"
#include "browser-panel-internal.hpp"

#include <util/base.h>

#include <QApplication>
#include <QMetaObject>
#include <QPointer>
#include <atomic>
#include <utility>

extern bool QueueCEFTask(std::function<void()> task);

/* ------------------------------------------------------------------------- */

namespace {

constexpr int kPanelInitRetryIntervalMs = 500;
constexpr int kPanelInitMaxAttempts = 20;

class PLSCookieReadVisitor : public CefCookieVisitor {
public:
	using ReadCallback = std::function<void(const std::list<PLSQCefCookieManager::Cookie> &)>;

	explicit PLSCookieReadVisitor(const ReadCallback &callback) : m_callback(callback) {}

	virtual ~PLSCookieReadVisitor() override { m_callback(m_cookies); }

	virtual bool Visit(const CefCookie &cookie, int, int, bool &) override
	{
		m_cookies.push_back(PLSQCefCookieManager::Cookie{
			CefString(cookie.name.str).ToString(), CefString(cookie.value.str).ToString(),
			CefString(cookie.domain.str).ToString(), CefString(cookie.path.str).ToString(),
			!!cookie.httponly});
		return true;
	}

private:
	ReadCallback m_callback;
	std::list<PLSQCefCookieManager::Cookie> m_cookies;

	IMPLEMENT_REFCOUNTING(PLSCookieReadVisitor);
};

} // namespace

void PLSQCefCookieManagerBase::ReadCookies(const std::string &site,
					   const std::function<void(const std::list<Cookie> &)> &cookies,
					   bool isOnlyHttp)
{
	CefRefPtr<CefCookieManager> cm = GetCefCookieManager();
	if (!cm) {
		cookies({});
		return;
	}

	cm->VisitUrlCookies(site, isOnlyHttp, new PLSCookieReadVisitor(cookies));
}

void PLSQCefCookieManagerBase::ReadAllCookies(const std::function<void(const std::list<Cookie> &)> &cookies)
{
	CefRefPtr<CefCookieManager> cm = GetCefCookieManager();
	if (!cm) {
		cookies({});
		return;
	}

	cm->VisitAllCookies(new PLSCookieReadVisitor(cookies));
}

bool PLSQCefCookieManagerBase::SetCookie(const std::string &url, const std::string &name, const std::string &value,
					 const std::string &domain, const std::string &path, bool isOnlyHttp)
{
	CefRefPtr<CefCookieManager> cm = GetCefCookieManager();
	if (!cm || url.empty())
		return false;

	CefCookie cookie;
	cef_string_utf8_to_utf16(name.c_str(), name.size(), &cookie.name);
	cef_string_utf8_to_utf16(value.c_str(), value.size(), &cookie.value);
	cef_string_utf8_to_utf16(domain.c_str(), domain.size(), &cookie.domain);
	cef_string_utf8_to_utf16(path.c_str(), path.size(), &cookie.path);

	if (isOnlyHttp) {
		cookie.httponly = true;
	} else {
		cookie.secure = true;
		cookie.same_site = CEF_COOKIE_SAME_SITE_NO_RESTRICTION;
	}

	return cm->SetCookie(url, cookie, nullptr);
}

/* ------------------------------------------------------------------------- */

QCefWidget *PLSQCefBase::create_widget(QWidget *parent, const std::string &url, const std::string &script,
				       QCefCookieManager *cookie_manager,
				       const std::map<std::string, std::string> &headers, bool allowPopups,
				       bool allowJavaScriptClose)
{
	PLSQCefCookieManagerBase *cmi = dynamic_cast<PLSQCefCookieManagerBase *>(cookie_manager);
	CefRefPtr<CefRequestContext> rqc = cmi ? cmi->GetCefRequestContext() : nullptr;

	QCefWidgetInternal *widget = new QCefWidgetInternal(parent, url, rqc);
	widget->script = script;
	widget->headers = headers;
	widget->allowAllPopups(allowPopups);
	widget->allowJavaScriptClose_ = allowJavaScriptClose;
	return widget;
}

/* ------------------------------------------------------------------------- */

struct PLSBrowserInitRetry::State {
	QPointer<QCefWidgetInternal> widget;
	std::atomic_bool cancelled{false};
	bool pending = false; // Qt thread only.
	int attempts = 0;     // Qt thread only.
};

PLSBrowserInitRetry::PLSBrowserInitRetry(QCefWidgetInternal *widget) : m_state(std::make_shared<State>())
{
	m_state->widget = widget;
}

bool PLSBrowserInitRetry::onShow()
{
	if (m_state->cancelled.load()) {
		// Keep old tasks cancelled; reopening uses a fresh retry state.
		auto state = std::make_shared<State>();
		state->widget = m_state->widget;
		m_state = std::move(state);
	}
	if (!m_state->pending)
		m_state->attempts = 0;
	return true;
}

bool PLSBrowserInitRetry::queue(std::function<void()> createBrowser)
{
	const auto state = m_state;
	auto *widget = state->widget.data();
	if (!widget || state->cancelled.load() || state->pending || state->attempts >= kPanelInitMaxAttempts)
		return false;
	state->pending = true;
	++state->attempts;
	// Resolve the QPointer and touch the timer only on the Qt thread.
	const auto finish = [state](bool created) {
		QMetaObject::invokeMethod(
			qApp,
			[state, created] {
				if (state->cancelled.load())
					return;
				auto *widget = state->widget.data();
				if (!widget)
					return;
				state->pending = false;
				widget->timer.stop();
				if (created) {
					blog(LOG_INFO, "[obs-browser]: Panel browser created (attempts=%d, widget=%p)", state->attempts, static_cast<void *>(widget));
#ifndef __APPLE__
					widget->Resize();
#endif
					return;
				}
				const bool retry = state->attempts < kPanelInitMaxAttempts && widget->isVisible();
				if (retry)
					widget->timer.start(kPanelInitRetryIntervalMs);
				else if (state->attempts >= kPanelInitMaxAttempts)
					blog(LOG_WARNING,
					     "[obs-browser]: Panel browser creation failed: attempt limit reached "
					     "(attempts=%d, widget=%p)",
					     state->attempts, static_cast<void *>(widget));
			},
			Qt::QueuedConnection);
	};
	const bool queued = QueueCEFTask([state, widget, createBrowser = std::move(createBrowser), finish] {
		if (state->cancelled.load())
			return;
		createBrowser();
		finish(widget->cefBrowser != nullptr);
	});
	if (!queued)
		finish(false);
	return queued;
}

void PLSBrowserInitRetry::cancel()
{
	m_state->cancelled.store(true);
	if (auto *widget = m_state->widget.data())
		widget->timer.stop();
}

/* ------------------------------------------------------------------------- */

PLSCefResourceRequestHandler::PLSCefResourceRequestHandler(const std::map<std::string, std::string> &headers)
	: m_headers(headers)
{
}

CefResourceRequestHandler::ReturnValue PLSCefResourceRequestHandler::OnBeforeResourceLoad(CefRefPtr<CefBrowser>,
											  CefRefPtr<CefFrame>,
											  CefRefPtr<CefRequest> request,
											  CefRefPtr<CefCallback>)
{
	for (const auto &header : m_headers)
		request->SetHeaderByName(header.first, header.second, true);

	return RV_CONTINUE;
}
