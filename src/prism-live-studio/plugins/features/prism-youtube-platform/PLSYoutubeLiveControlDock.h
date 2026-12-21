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

class PLSYoutubeLiveControlDock : public QWidget {
public:
	explicit PLSYoutubeLiveControlDock(QWidget *parent = nullptr);
	~PLSYoutubeLiveControlDock() override;

	bool initBrowser(QCef *cef, QCefCookieManager *cookieManager);

	void shutdownBrowser();

protected:
	void showEvent(QShowEvent *event) override;

private:
	QString buildUrl() const;

	QCefWidget *m_cefWidget = nullptr;
	bool m_shuttingDown = false;
};
