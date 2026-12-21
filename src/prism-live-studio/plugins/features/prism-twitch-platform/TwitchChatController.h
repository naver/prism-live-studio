/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PRISM_TWITCH_CHAT_CONTROLLER_H
#define PRISM_TWITCH_CHAT_CONTROLLER_H

#include <QObject>
#include <QPointer>
#include <Enums.h>

class QDockWidget;
class QEvent;
class QMainWindow;
class QTimer;
class QWidget;

struct QCef;
struct QCefCookieManager;
class QCefWidget;

class TwitchChatController final : public QObject {
	Q_OBJECT

public:
	explicit TwitchChatController(QObject *parent = nullptr);
	~TwitchChatController() override;

	bool show(const QString &login);
	void remove();
	bool isVisible() const;

private:
	bool eventFilter(QObject *watched, QEvent *event) override;
	bool createDock(const QString &login, quint64 generation);
	bool startRequestedChat();
	void ensureBrowserCreated();
	void createBrowser();
	void stopCefInitialization();
	void handleDashboardUiLoadedChanged(bool loaded);
	void handlePlatformConnectionChanged(pls::PlatformId platformId, bool connected);
	void reconcileDock();
	void destroyDock();
	void applyDockState(QMainWindow *main, QDockWidget *dock);

	QPointer<QDockWidget> m_dock;
	QPointer<QWidget> m_content;
	QPointer<QCefWidget> m_browser;
	QPointer<QTimer> m_cefInitTimer;
	QCef *m_cef = nullptr;
	QCefCookieManager *m_cookieManager = nullptr;
	QString m_requestedLogin;
	QString m_activeLogin;
	quint64 m_generation = 0;
	int m_cefPollAttempts = 0;
	bool m_dockRegistered = false;
	bool m_browserInitInProgress = false;
	bool m_dashboardUiLoaded = false;
	bool m_reconcilePending = false;
	bool m_removing = false;
};

#endif // PRISM_TWITCH_CHAT_CONTROLLER_H
