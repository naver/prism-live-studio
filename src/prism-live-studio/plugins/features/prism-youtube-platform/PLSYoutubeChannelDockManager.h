/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

struct QCefCookieManager;
struct QCef;
class PLSYoutubeChannelDockManager {
public:
	static void updateUrl(bool force = false);
	static void ensureBrowsersCreated();
	static void destroyDocks(bool clearCookies = false);
	static void registerLifecycleCallbacks();
	static void unregisterLifecycleCallbacks();

private:
	static void initializeCefAsync();
	static void finishCefInitialization();
	static void initializeDocks(QCef *cef, QCefCookieManager *cookieManager);
	static QCefCookieManager *createSharedCookieManager(QCef *cef);
	static void resetCefInitialization();

	static void createDocks();
};
