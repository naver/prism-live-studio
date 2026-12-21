/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

// panel cookie & header extensions formerly provided via the libbrowser wrapper
// must stay free of CEF types: exposed to plugins via OBS::browser-panels, which does not propagate the
// CEF SDK include paths (mirrors browser-panel.hpp)

#include "browser-panel.hpp"

#include <functional>
#include <list>
#include <map>
#include <string>

struct PLSQCefCookieManager : public QCefCookieManager {
	virtual ~PLSQCefCookieManager() override {}

	struct Cookie {
		std::string name;
		std::string value;
		std::string domain;
		std::string path;
		bool isOnlyHttp = false;
	};

	virtual void ReadCookies(const std::string &site, const std::function<void(const std::list<Cookie> &)> &cookies,
				 bool isOnlyHttp) = 0;
	virtual void ReadAllCookies(const std::function<void(const std::list<Cookie> &)> &cookies) = 0;
	virtual bool SetCookie(const std::string &url, const std::string &name, const std::string &value,
			       const std::string &domain, const std::string &path, bool isOnlyHttp) = 0;
};

/* ------------------------------------------------------------------------- */

class PLSQCefWidget : public QCefWidget {
	Q_OBJECT

protected:
	inline PLSQCefWidget(QWidget *parent) : QCefWidget(parent) {}

signals:
	void loadEnded();
};

/* ------------------------------------------------------------------------- */

struct PLSQCef : public QCef {
	virtual ~PLSQCef() override {}

	virtual QCefWidget *
	create_widget(QWidget *parent, const std::string &url, const std::string &script,
		      QCefCookieManager *cookie_manager,
		      const std::map<std::string, std::string> &headers = std::map<std::string, std::string>(),
		      bool allowPopups = false, bool allowJavaScriptClose = false) = 0;
};
