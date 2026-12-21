/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QString>
#include <QWidget>

class QCefWidget;
struct QCef;
struct QCefCookieManager;

class PLSYoutubeChatDock : public QWidget {
public:
	explicit PLSYoutubeChatDock(QWidget *parent = nullptr);
	~PLSYoutubeChatDock() override;

	bool initBrowser(QCef *cef, QCefCookieManager *cookieManager);
	void updateUrl(bool force);

	void shutdownBrowser();

protected:
	void showEvent(QShowEvent *event) override;

private:
	QString getUrl();

	QCefWidget *m_cefWidget = nullptr;
	QString m_placeholderUrl;
	QString m_currentUrl{};
	bool m_shuttingDown = false;
};
