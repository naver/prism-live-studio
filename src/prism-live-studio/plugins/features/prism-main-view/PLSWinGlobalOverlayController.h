/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QObject>
#include <QPointer>
#include <QRect>

#include <memory>
#include <vector>

class QDockWidget;
class QEvent;
class QMainWindow;
class QWidget;
class PLSOnboardingStepWindow;

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

class PLSWinGlobalOverlayController final : public QObject {
public:
	explicit PLSWinGlobalOverlayController(QMainWindow *mainWindow);
	~PLSWinGlobalOverlayController() override;

	PLSWinGlobalOverlayController(const PLSWinGlobalOverlayController &) = delete;
	PLSWinGlobalOverlayController &operator=(const PLSWinGlobalOverlayController &) = delete;

	void show();
	void showIfNeeded();
	void hide();
	bool isVisible() const;
	static bool isOnboardingCompleted();

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
#ifdef _WIN32
	struct MaskWindow {
		QPointer<QWidget> host;
		PLSWinGlobalOverlayController *owner = nullptr;
		HWND visual = nullptr;
		HWND inputShield = nullptr;
	};

	static LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
	static ATOM registerWindowClass();

	bool createMask(QWidget *host);
	void destroyMasks();
	void syncAll();
	void syncMask(MaskWindow &mask);
	bool updateLayer(HWND hwnd, const RECT &rect, BYTE alpha, const QRect &highlightRect, const QRect &secondaryHighlightRect, bool drawHighlightBorder, bool drawSecondaryHighlightBorder,
			 int highlightCornerRadius, int secondaryHighlightCornerRadius);
	static bool isUsableHost(QWidget *host);
	static HWND hostWindowId(QWidget *host);
	HWND stepWindowOwner() const;
	static bool getVisibleWindowRect(HWND hwnd, RECT &rect);
	static QRect widgetScreenRect(QWidget *widget);
	static QRect widgetGlobalRect(QWidget *widget);
	static bool getClientScreenRect(HWND hwnd, RECT &rect);
	static void warnWin32Failure(const char *operation);
	QDockWidget *ensureDashboardVisibleAndFocused();

	std::vector<std::unique_ptr<MaskWindow>> m_masks;
#endif

	void ensureStepWindow();
	void destroyStepWindow(bool deferred);
	void updateStepTarget();
	void syncStepWindow();
	void scheduleModalSync();
	void scheduleGeometrySync();
	void markOnboardingCompleted();
	void setStep(int step);

	QPointer<PLSOnboardingStepWindow> m_stepWindow;
	QPointer<QWidget> m_highlightOwner;
	QPointer<QWidget> m_highlightRectOwner;
	QRect m_highlightRect;
	QRect m_secondaryHighlightRect;
	QRect m_highlightQtRect;
	int m_step = 1;

	QPointer<QMainWindow> m_mainWindow;
	bool m_visible = false;
	bool m_applicationEventFilterInstalled = false;
	bool m_modalSyncPending = false;
	quint64 m_geometrySyncGeneration = 0;
	bool m_dashboardFocusEnsured = false;
};
