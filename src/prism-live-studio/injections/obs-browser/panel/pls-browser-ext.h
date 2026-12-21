/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

// internal (non-exported) implementation for PLSBrowserPanel.h
// not part of OBS::browser-panels, so CEF types are fine here. Implements the Cookie / create_widget
// logic once so obs-browser upstream files only need a tiny accessor override each.

#include "PLSBrowserPanel.h"
#include "cef-headers.hpp"

#include <memory>

struct PLSQCefCookieManagerBase : public PLSQCefCookieManager {
	virtual void ReadCookies(const std::string &site, const std::function<void(const std::list<Cookie> &)> &cookies,
				 bool isOnlyHttp) override;
	virtual void ReadAllCookies(const std::function<void(const std::list<Cookie> &)> &cookies) override;
	virtual bool SetCookie(const std::string &url, const std::string &name, const std::string &value,
			       const std::string &domain, const std::string &path, bool isOnlyHttp) override;

	virtual CefRefPtr<CefCookieManager> GetCefCookieManager() const = 0;
	virtual CefRefPtr<CefRequestContext> GetCefRequestContext() const = 0;
};

/* ------------------------------------------------------------------------- */

struct PLSQCefBase : public PLSQCef {
	virtual QCefWidget *create_widget(QWidget *parent, const std::string &url, const std::string &script,
					  QCefCookieManager *cookie_manager,
					  const std::map<std::string, std::string> &headers, bool allowPopups,
					  bool allowJavaScriptClose) override;
};

/* ------------------------------------------------------------------------- */

class QCefWidgetInternal;

class PLSBrowserInitRetry {
public:
	explicit PLSBrowserInitRetry(QCefWidgetInternal *widget);
	bool onShow();
	bool queue(std::function<void()> createBrowser);
	void cancel();

private:
	struct State;
	std::shared_ptr<State> m_state;
};

/* ------------------------------------------------------------------------- */

class PLSCefResourceRequestHandler : public CefResourceRequestHandler {
public:
	explicit PLSCefResourceRequestHandler(const std::map<std::string, std::string> &headers);

	virtual CefResourceRequestHandler::ReturnValue OnBeforeResourceLoad(CefRefPtr<CefBrowser> browser,
									    CefRefPtr<CefFrame> frame,
									    CefRefPtr<CefRequest> request,
									    CefRefPtr<CefCallback> callback) override;

private:
	std::map<std::string, std::string> m_headers;

	IMPLEMENT_REFCOUNTING(PLSCefResourceRequestHandler);
};
