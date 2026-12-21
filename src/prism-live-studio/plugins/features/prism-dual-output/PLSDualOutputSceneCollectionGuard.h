/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <functional>
#include <vector>

#include <obs.h>
#include <obs-data.h>
#include <obs-hotkey.h>

#include <qlist.h>
#include <qobject.h>
#include <qpointer.h>

class QAction;
class QEvent;
class QMenu;
class QMenuBar;
class QString;
class QWidget;

class PLSDualOutputSceneCollectionGuard final : public QObject {
public:
	using ShouldBlock = std::function<bool()>;
	using ShouldSuspendOutputHotkeys = std::function<bool()>;
	using BlockedHandler = std::function<void()>;

	PLSDualOutputSceneCollectionGuard(QMenu *menu, ShouldBlock shouldBlock, ShouldSuspendOutputHotkeys shouldSuspendOutputHotkeys,
					  BlockedHandler blockedHandler);
	~PLSDualOutputSceneCollectionGuard() override;
	static bool isOutputStartBlocked();
	void watchForMenu(QWidget *mainWindow);
	void ensureAddSceneCollectionHookInstalled();
	bool blockSceneCollectionRequest();
	void deactivateHookDispatch();
	void stopHookDispatchForProcessExit();

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	enum class BlockRequestSource { UserAction, FrontendApi };
	static void installAddSceneCollectionHook();

	void attachMenu(QMenu *menu);
	void stopWatchingForMenu();
	struct ApiProxyBinding {
		QPointer<QAction> guardedAction;
		QPointer<QAction> proxy;
	};
	struct HotkeyBindingSnapshot {
		obs_hotkey_id id;
		obs_data_array_t *bindings;
	};

	bool checkAndBlock(QAction *action, BlockRequestSource source);
	void installSceneCollectionActionHook(QAction *action);
	void cacheOutputStartHotkeyIds();
	bool suspendOutputStartHotkeys(QAction *action);
	void restoreOutputStartHotkeys();
	void scheduleOutputStartHotkeyRestore();
	void cleanupApiProxyBindings();
	void removeApiProxyFor(QAction *action);
	QAction *findActionByFileName(const QString &fileName) const;
	void triggerApiProxy(QPointer<QAction> proxy, QPointer<QAction> guardedAction);
	void suppressNextUserAction();
	void installApiProxies();
	void installApiProxy(QAction *action);

	QPointer<QMenu> m_menu;
	QPointer<QWidget> m_mainWindow;
	QPointer<QMenuBar> m_menuBar;
	ShouldBlock m_shouldBlock;
	ShouldSuspendOutputHotkeys m_shouldSuspendOutputHotkeys;
	BlockedHandler m_blockedHandler;
	QList<ApiProxyBinding> m_apiProxyBindings;
	std::vector<obs_hotkey_id> m_registeredOutputStartHotkeyIds;
	std::vector<HotkeyBindingSnapshot> m_outputStartHotkeyBindings;
	bool m_outputStartHotkeyIdsCached = false;
	bool m_outputStartHotkeysSuspended = false;
	bool m_outputStartHotkeyRestoreCheckScheduled = false;
	bool m_menuLookupScheduled = false;
	bool m_suppressNextUserAction = false;
};
