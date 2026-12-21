/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <functional>

#include <QDialog>
#include <QUrl>

class QCef;
class QCefCookieManager;
class QCefWidget;

class KickLoginDialog final : public QDialog {
public:
	using Completion = std::function<void(bool success, bool canceled, const QString &code, const QString &errorMessage)>;

	KickLoginDialog(QWidget *parent, const QUrl &loginUrl, const QUrl &callbackUrl, const QString &state, Completion completion);
	~KickLoginDialog() override;

	bool init();
	void reject() override;
	void completeLogin();
	void showRetryableLoginError(const QString &message);
	void restartLoginAttempt();

private:
	bool waitForCefInit(QCef *cef);
	bool clearCookies();
	void inspectUrl(const QString &url);
	void finish(bool canceled, const QString &errorMessage = {});
	void finishCanceled();
	void finishWithError(const QString &errorMessage);

	Completion m_completion;
	QUrl m_loginUrl;
	QUrl m_callbackUrl;
	QString m_state;
	QCef *m_cef = nullptr;
	QCefCookieManager *m_cookieManager = nullptr;
	QCefWidget *m_browser = nullptr;
	bool m_initialized = false;
	bool m_finished = false;
	bool m_codeReceived = false;
	bool m_errorAlertShowing = false;
};

void destroyKickCookieManager();
