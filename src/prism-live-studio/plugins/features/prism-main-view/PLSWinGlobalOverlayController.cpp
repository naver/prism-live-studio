/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSWinGlobalOverlayController.h"

#include "PLSSideBar.h"
#include "PLSOnboardingStepWindow.h"

#include <CommonCSS.h>
#include <Enums.h>
#include <IChannelDashboard.h>
#include <InstanceManager.h>
#include <liblog.h>
#include <libutils-api.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>

#include <QApplication>
#include <QColor>
#include <QDialog>
#include <QDockWidget>
#include <QEvent>
#include <QGuiApplication>
#include <QLayout>
#include <QMainWindow>
#include <QScreen>
#include <QTimer>
#include <QWidget>

#include <algorithm>
#include <libprism.h>

namespace {

constexpr char kOnboardingConfigSection[] = "PRISM";
constexpr char kOnboardingCompletedConfigKey[] = "OnboardingCompleted";

} // namespace

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <dwmapi.h>
#pragma comment(lib, "Dwmapi.lib")
#endif

PLSWinGlobalOverlayController::PLSWinGlobalOverlayController(QMainWindow *mainWindow) : QObject(mainWindow), m_mainWindow(mainWindow)
{
	setObjectName(QStringLiteral("PLSWinGlobalOverlayController"));
}

PLSWinGlobalOverlayController::~PLSWinGlobalOverlayController()
{
	destroyStepWindow(false);
	hide();
}

void PLSWinGlobalOverlayController::show()
{
	if (m_visible || !m_mainWindow)
		return;

#ifdef _WIN32
	m_visible = true;
	m_step = 1;
	m_dashboardFocusEnsured = false;
	m_highlightOwner = m_mainWindow.data();
	m_highlightRectOwner = m_mainWindow.data();
	m_highlightRect = {};
	m_secondaryHighlightRect = {};
	m_highlightQtRect = {};

	createMask(m_mainWindow);
	for (QDockWidget *dock : m_mainWindow->findChildren<QDockWidget *>()) {
		if (!dock->isFloating() || !dock->isVisible())
			continue;

		createMask(dock);
	}
	// Dock destruction hooks are intentionally not needed while the title-bar
	// input is blocked; hide() owns the single cleanup path for all masks.

	if (m_masks.empty())
		m_visible = false;
	else {
		if (qApp) {
			qApp->installEventFilter(this);
			m_applicationEventFilterInstalled = true;
		}
		ensureStepWindow();
		updateStepTarget();
		syncStepWindow();
		m_stepWindow->show();
		syncStepWindow();
		pls_async_call_mt(this, [this] {
			pls_check_app_exiting();
			if (!m_visible)
				return;
			updateStepTarget();
			syncAll();
		});
	}
#else
	// The onboarding overlay is intentionally implemented only for Windows.
#endif
}

void PLSWinGlobalOverlayController::showIfNeeded()
{
	if (m_visible || !m_mainWindow)
		return;
	if (isOnboardingCompleted())
		return;
	if (!m_mainWindow->isVisible())
		m_mainWindow->show();
	show();
}

void PLSWinGlobalOverlayController::hide()
{
	if (!m_visible)
		return;

#ifdef _WIN32
	if (m_applicationEventFilterInstalled && qApp) {
		qApp->removeEventFilter(this);
		m_applicationEventFilterInstalled = false;
	}
	m_modalSyncPending = false;
	destroyStepWindow(true);
	m_highlightOwner = nullptr;
	m_highlightRectOwner = nullptr;
	m_highlightRect = {};
	m_secondaryHighlightRect = {};
	m_highlightQtRect = {};
	destroyMasks();
#endif

	m_visible = false;
	m_dashboardFocusEnsured = false;
}

bool PLSWinGlobalOverlayController::isVisible() const
{
	return m_visible;
}

void PLSWinGlobalOverlayController::ensureStepWindow()
{
	if (m_stepWindow || !m_mainWindow)
		return;

	m_stepWindow = new PLSOnboardingStepWindow(
		m_mainWindow, [this] { setStep(m_step - 1); },
		[this] {
			if (m_step >= 3) {
				markOnboardingCompleted();
				hide();
				deleteLater();
			} else {
				setStep(m_step + 1);
			}
		});
	m_stepWindow->setStep(m_step);
}

void PLSWinGlobalOverlayController::destroyStepWindow(bool deferred)
{
	if (!m_stepWindow)
		return;

	PLSOnboardingStepWindow *stepWindow = m_stepWindow.data();
	m_stepWindow = nullptr;
	stepWindow->hide();
	if (deferred)
		stepWindow->deleteLater();
	else
		delete stepWindow;
}

bool PLSWinGlobalOverlayController::isOnboardingCompleted()
{
	if (config_t *globalConfig = obs_frontend_get_global_config())
		return config_get_bool(globalConfig, kOnboardingConfigSection, kOnboardingCompletedConfigKey);
	return false;
}

void PLSWinGlobalOverlayController::markOnboardingCompleted()
{
	if (config_t *globalConfig = obs_frontend_get_global_config()) {
		config_set_bool(globalConfig, kOnboardingConfigSection, kOnboardingCompletedConfigKey, true);
		config_save_safe(globalConfig, "tmp", nullptr);
	}
}

void PLSWinGlobalOverlayController::setStep(int step)
{
	const int boundedStep = std::clamp(step, 1, 3);
	if (m_step != boundedStep)
		m_dashboardFocusEnsured = false;
	m_step = boundedStep;
	if (!m_visible)
		return;

	ensureStepWindow();
	if (m_stepWindow)
		m_stepWindow->setStep(m_step);
	updateStepTarget();
	syncAll();
}

void PLSWinGlobalOverlayController::scheduleModalSync()
{
	if (m_modalSyncPending)
		return;

	m_modalSyncPending = true;
	pls_async_call_mt(this, [this] {
		pls_check_app_exiting();
		m_modalSyncPending = false;
		if (m_visible)
			syncAll();
	});
}

void PLSWinGlobalOverlayController::scheduleGeometrySync()
{
	const quint64 generation = ++m_geometrySyncGeneration;
	pls_async_call_mt(this, [this, generation] {
		pls_check_app_exiting();
		if (generation != m_geometrySyncGeneration || !m_visible)
			return;
		updateStepTarget();
		syncAll();
	});
}

#ifdef _WIN32
QDockWidget *PLSWinGlobalOverlayController::ensureDashboardVisibleAndFocused()
{
	if (!m_mainWindow)
		return nullptr;

	auto *streamingDock = m_mainWindow->findChild<QDockWidget *>(QStringLiteral("prismMultistreamControlDock"));
	const auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard);
	const bool focusDashboard = !m_dashboardFocusEnsured;

	if (dashboard && focusDashboard) {
		dashboard->setDashboardVisible(true, true);
		streamingDock = m_mainWindow->findChild<QDockWidget *>(QStringLiteral("prismMultistreamControlDock"));
		if (streamingDock) {
			m_dashboardFocusEnsured = true;
			pls_async_call_mt(this, [this] {
				pls_check_app_exiting();
				if (m_visible) {
					updateStepTarget();
					syncAll();
				}
			});
		}
	}
	return streamingDock;
}
#endif

void PLSWinGlobalOverlayController::updateStepTarget()
{
#ifdef _WIN32
	m_highlightOwner = m_mainWindow.data();
	m_highlightRectOwner = m_mainWindow.data();
	m_highlightRect = {};
	m_secondaryHighlightRect = {};
	m_highlightQtRect = {};
	if (!m_mainWindow)
		return;

	QWidget *target = nullptr;
	if (m_step == 1) {
		target = PLSSideBar::instance();
		const QRect sideBarRect = widgetScreenRect(target);
		RECT clientRect = {};
		if (sideBarRect.isValid() && getClientScreenRect(hostWindowId(m_mainWindow), clientRect)) {
			m_highlightRect = sideBarRect;
			m_highlightRect.setTop(clientRect.top);
			const QRect sideBarQtRect = widgetGlobalRect(target);
			const QRect mainWindowQtRect = widgetGlobalRect(m_mainWindow);
			if (sideBarQtRect.isValid() && mainWindowQtRect.isValid()) {
				m_highlightQtRect = sideBarQtRect;
				m_highlightQtRect.setTop(mainWindowQtRect.top());
			}
			return;
		}
	} else if (m_step == 2) {
		auto *sideBar = PLSSideBar::instance();
		auto *streamingDock = ensureDashboardVisibleAndFocused();
		QWidget *streamingButton = sideBar ? sideBar->widget(pls::SideBarButtonIndex::ChannelDashboard) : nullptr;
		if (streamingDock && streamingDock->isFloating())
			m_highlightRectOwner = streamingDock;
		m_highlightRect = widgetScreenRect(streamingDock);
		m_secondaryHighlightRect = widgetScreenRect(streamingButton);
		m_highlightQtRect = widgetGlobalRect(streamingButton);
		if (!m_highlightQtRect.isValid())
			m_highlightQtRect = widgetGlobalRect(streamingDock);
		if (const QRect sideBarQtRect = widgetGlobalRect(sideBar); sideBarQtRect.isValid() && m_highlightQtRect.isValid())
			m_highlightQtRect.moveLeft(sideBarQtRect.left());
		return;
	}

	if (m_step == 3) {
		auto *sideBar = PLSSideBar::instance();
		if (!sideBar)
			return;
		target = sideBar;

		const QRect sideBarRect = widgetScreenRect(sideBar);
		auto separators = sideBar->findChildren<QWidget *>(QStringLiteral("sideBarSeparator"));
		separators.erase(std::remove_if(separators.begin(), separators.end(), [this](QWidget *separator) { return !widgetScreenRect(separator).isValid(); }), separators.end());
		std::sort(separators.begin(), separators.end(), [this](QWidget *left, QWidget *right) { return widgetScreenRect(left).top() < widgetScreenRect(right).top(); });
		QWidget *firstSeparator = separators.isEmpty() ? nullptr : separators.front();
		QWidget *bottomButtonsAnchor = sideBar->bottomButtonsAnchor();
		const QRect firstSeparatorRect = widgetScreenRect(firstSeparator);
		const QRect bottomButtonsAnchorRect = widgetScreenRect(bottomButtonsAnchor);
		if (sideBarRect.isValid() && firstSeparatorRect.isValid() && bottomButtonsAnchorRect.isValid()) {
			const int top = firstSeparatorRect.bottom() + 1;
			const int bottom = bottomButtonsAnchorRect.top() - 1;
			m_highlightRect = QRect(sideBarRect.left(), top, sideBarRect.width(), bottom - top + 1);
			const QRect sideBarQtRect = widgetGlobalRect(sideBar);
			const QRect firstSeparatorQtRect = widgetGlobalRect(firstSeparator);
			const QRect bottomButtonsAnchorQtRect = widgetGlobalRect(bottomButtonsAnchor);
			if (sideBarQtRect.isValid() && firstSeparatorQtRect.isValid() && bottomButtonsAnchorQtRect.isValid()) {
				const int qtTop = firstSeparatorQtRect.bottom() + 1;
				const int qtBottom = bottomButtonsAnchorQtRect.top() - 1;
				m_highlightQtRect = QRect(sideBarQtRect.left(), qtTop, sideBarQtRect.width(), qtBottom - qtTop + 1);
			}
			return;
		}
	}

	m_highlightRect = widgetScreenRect(target);
	m_highlightQtRect = widgetGlobalRect(target);
#else
	// The onboarding target geometry is intentionally implemented only for Windows.
#endif
}

void PLSWinGlobalOverlayController::syncStepWindow()
{
	if (!m_visible || !m_stepWindow || !m_mainWindow || !m_mainWindow->isVisible())
		return;

	const bool modalActive = QApplication::activeModalWidget() != nullptr;
	constexpr int kArrowTopInCard = 38;
	constexpr int kArrowCenterOffset = 11 / 2;
	constexpr int kStepWindowYOffset = 2;
	constexpr int kStepWindowScreenMargin = 4;

#ifdef _WIN32
	HWND modalWindow = nullptr;
	if (QWidget *modal = QApplication::activeModalWidget())
		modalWindow = hostWindowId(modal);

	if (const HWND owner = stepWindowOwner()) {
		const HWND stepWindow = reinterpret_cast<HWND>(m_stepWindow->winId());
		if (stepWindow && IsWindow(stepWindow)) {
			SetLastError(ERROR_SUCCESS);
			SetWindowLongPtrW(stepWindow, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(owner));
			if (GetLastError() != ERROR_SUCCESS)
				warnWin32Failure("SetWindowLongPtrW(GWLP_HWNDPARENT)");
			const HWND zOrderAnchor = modalWindow && IsWindow(modalWindow) ? modalWindow : owner;
			SetWindowPos(stepWindow, zOrderAnchor, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
		}
	}
#endif

	m_stepWindow->adjustSize();
	QRect available = m_mainWindow->screen() ? m_mainWindow->screen()->availableGeometry() : m_mainWindow->frameGeometry();
	QPoint position(available.center().x() - m_stepWindow->width() / 2, available.center().y() - m_stepWindow->height() / 2);
	if (m_highlightQtRect.isValid()) {
		if (auto *screen = QGuiApplication::screenAt(m_highlightQtRect.center()))
			available = screen->availableGeometry();
		position.setX(m_highlightQtRect.left() - m_stepWindow->width() + PLSOnboardingStepWindow::kOuterShadowMargin);
		position.setY(m_step == 2 ? m_highlightQtRect.center().y() - PLSOnboardingStepWindow::kOuterShadowMargin - kArrowTopInCard - kArrowCenterOffset - kStepWindowYOffset
					  : m_highlightQtRect.center().y() - m_stepWindow->height() / 2);
	}

	if (!available.isValid())
		return;

	position.ry() += kStepWindowYOffset;
	const auto clampWindowCoordinate = [kStepWindowScreenMargin](int value, int screenStart, int screenExtent, int windowExtent) {
		const int maxStart = screenStart + screenExtent - windowExtent;
		if (maxStart <= screenStart)
			return screenStart;

		const int margin = std::min(kStepWindowScreenMargin, (maxStart - screenStart) / 2);
		return std::clamp(value, screenStart + margin, maxStart - margin);
	};
	position.setX(clampWindowCoordinate(position.x(), available.left(), available.width(), m_stepWindow->width()));
	position.setY(clampWindowCoordinate(position.y(), available.top(), available.height(), m_stepWindow->height()));
	m_stepWindow->move(position);
	if (modalActive)
		return;

	m_stepWindow->raise();
	m_stepWindow->activateWindow();
	m_stepWindow->setFocus();
}

bool PLSWinGlobalOverlayController::eventFilter(QObject *watched, QEvent *event)
{
	if (!m_visible)
		return QObject::eventFilter(watched, event);

#ifdef _WIN32
	bool isOverlayHost = false;
	for (const auto &mask : m_masks) {
		if (mask->host == watched) {
			isOverlayHost = true;
			break;
		}
	}

	if (auto *widget = qobject_cast<QWidget *>(watched); widget && widget->isWindow()) {
		const bool dialogLifecycleEvent = event->type() == QEvent::Show || event->type() == QEvent::Hide || event->type() == QEvent::Close || event->type() == QEvent::Destroy;
		const bool modalDialog = widget->isModal() || qobject_cast<QDialog *>(widget) || widget == QApplication::activeModalWidget();
		if (dialogLifecycleEvent && modalDialog)
			scheduleModalSync();
	}

	if (isOverlayHost) {
		switch (event->type()) {
		case QEvent::Move:
		case QEvent::Resize:
		case QEvent::WindowStateChange:
		case QEvent::Show:
		case QEvent::Hide:
			scheduleGeometrySync();
			break;
		default:
			break;
		}
	}
#else
	Q_UNUSED(watched)
	Q_UNUSED(event)
#endif

	return QObject::eventFilter(watched, event);
}

#ifdef _WIN32
namespace {

constexpr wchar_t kOverlayWindowClass[] = L"PRISMWinGlobalOverlayWindow";
constexpr BYTE kVisualMaskAlpha = 153; // 60% opacity
constexpr BYTE kHighlightMaskAlpha = 35;
constexpr BYTE kInputShieldAlpha = 1;
constexpr int kHighlightBorderWidth = 1;
constexpr int kStepButtonCornerRadius = 6;

bool isInsideRoundedRect(int x, int y, int width, int height, int radius)
{
	if (width <= 0 || height <= 0)
		return false;
	if (radius <= 0)
		return x >= 0 && x < width && y >= 0 && y < height;

	const int corner = std::min(radius, std::min(width, height) / 2);
	int dx = 0;
	int dy = 0;
	if (x < corner)
		dx = corner - 1 - x;
	else if (x >= width - corner)
		dx = x - (width - corner);
	if (y < corner)
		dy = corner - 1 - y;
	else if (y >= height - corner)
		dy = y - (height - corner);

	return dx <= 0 || dy <= 0 || dx * dx + dy * dy < corner * corner;
}

} // namespace

ATOM PLSWinGlobalOverlayController::registerWindowClass()
{
	static const ATOM atom = [] {
		WNDCLASSEXW windowClass = {};
		windowClass.cbSize = sizeof(windowClass);
		windowClass.hInstance = GetModuleHandleW(nullptr);
		windowClass.lpfnWndProc = &PLSWinGlobalOverlayController::windowProc;
		windowClass.lpszClassName = kOverlayWindowClass;
		windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
		const ATOM registered = RegisterClassExW(&windowClass);
		if (!registered && GetLastError() == ERROR_CLASS_ALREADY_EXISTS)
			return static_cast<ATOM>(1);
		return registered;
	}();

	if (!atom)
		warnWin32Failure("RegisterClassExW");

	return atom;
}

LRESULT CALLBACK PLSWinGlobalOverlayController::windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	auto *mask = reinterpret_cast<MaskWindow *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
	if (message == WM_NCCREATE) {
		const auto *createStruct = reinterpret_cast<const CREATESTRUCTW *>(lParam);
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(createStruct->lpCreateParams));
		mask = static_cast<MaskWindow *>(createStruct->lpCreateParams);
	}

	switch (message) {
	case WM_SETTINGCHANGE:
	case WM_DISPLAYCHANGE:
	case WM_DPICHANGED:
		if (mask && mask->owner)
			mask->owner->scheduleGeometrySync();
		break;
	case WM_NCHITTEST:
		// Keep both client and non-client input on the overlay. This blocks
		// caption buttons and resize borders while onboarding is active.
		return HTCLIENT;
	case WM_MOUSEACTIVATE:
		return MA_NOACTIVATE;
	case WM_ERASEBKGND:
		return 1;
	case WM_CLOSE:
		return 0;
	case WM_NCDESTROY:
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
		break;
	default:
		break;
	}

	return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool PLSWinGlobalOverlayController::isUsableHost(QWidget *host)
{
	if (!host || !host->isVisible())
		return false;

	const HWND hwnd = hostWindowId(host);
	return hwnd && IsWindow(hwnd) && IsWindowVisible(hwnd) && !IsIconic(hwnd);
}

HWND PLSWinGlobalOverlayController::hostWindowId(QWidget *host)
{
	return host ? reinterpret_cast<HWND>(host->winId()) : nullptr;
}

HWND PLSWinGlobalOverlayController::stepWindowOwner() const
{
	for (const auto &mask : m_masks) {
		if (mask->host == m_highlightOwner && mask->inputShield && IsWindow(mask->inputShield))
			return mask->inputShield;
	}
	return nullptr;
}

bool PLSWinGlobalOverlayController::getVisibleWindowRect(HWND hwnd, RECT &rect)
{
	if (!hwnd)
		return false;

	if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rect, sizeof(rect))))
		return true;

	return GetWindowRect(hwnd, &rect) != FALSE;
}

QRect PLSWinGlobalOverlayController::widgetScreenRect(QWidget *widget)
{
	if (!widget || !widget->isVisible())
		return {};

	RECT rect = {};
	const HWND hwnd = hostWindowId(widget);
	if (!hwnd || !GetWindowRect(hwnd, &rect))
		return {};

	return QRect(rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
}

QRect PLSWinGlobalOverlayController::widgetGlobalRect(QWidget *widget)
{
	if (!widget || !widget->isVisible())
		return {};

	return QRect(widget->mapToGlobal(QPoint(0, 0)), widget->size());
}

bool PLSWinGlobalOverlayController::getClientScreenRect(HWND hwnd, RECT &rect)
{
	if (!hwnd || !GetClientRect(hwnd, &rect))
		return false;

	POINT topLeft = {rect.left, rect.top};
	POINT bottomRight = {rect.right, rect.bottom};
	if (!ClientToScreen(hwnd, &topLeft) || !ClientToScreen(hwnd, &bottomRight))
		return false;

	rect.left = topLeft.x;
	rect.top = topLeft.y;
	rect.right = bottomRight.x;
	rect.bottom = bottomRight.y;
	return true;
}

bool PLSWinGlobalOverlayController::createMask(QWidget *host)
{
	if (!isUsableHost(host) || !registerWindowClass())
		return false;

	const HWND owner = hostWindowId(host);
	for (const auto &mask : m_masks) {
		if (mask->host == host)
			return true;
	}

	RECT visualRect = {};
	if (!getVisibleWindowRect(owner, visualRect)) {
		warnWin32Failure("GetWindowRect");
		return false;
	}
	// DWM's extended frame bounds exclude the invisible resize border. The input shield
	// must cover the regular window rect so edge dragging cannot reach the host window.
	RECT inputRect = {};
	if (!GetWindowRect(owner, &inputRect)) {
		warnWin32Failure("GetWindowRect input shield");
		return false;
	}

	auto mask = std::make_unique<MaskWindow>();
	mask->host = host;
	mask->owner = this;
	mask->visual = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE, kOverlayWindowClass, L"", WS_POPUP, visualRect.left, visualRect.top, visualRect.right - visualRect.left,
				       visualRect.bottom - visualRect.top, owner, nullptr, GetModuleHandleW(nullptr), mask.get());
	if (!mask->visual) {
		warnWin32Failure("CreateWindowExW visual mask");
		return false;
	}

	mask->inputShield = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE, kOverlayWindowClass, L"", WS_POPUP, inputRect.left, inputRect.top, inputRect.right - inputRect.left,
					    inputRect.bottom - inputRect.top, owner, nullptr, GetModuleHandleW(nullptr), mask.get());
	if (!mask->inputShield) {
		warnWin32Failure("CreateWindowExW input shield");
		DestroyWindow(mask->visual);
		return false;
	}

	m_masks.emplace_back(std::move(mask));
	syncMask(*m_masks.back());
	return true;
}

void PLSWinGlobalOverlayController::destroyMasks()
{
	for (const auto &mask : m_masks) {
		if (mask->inputShield && IsWindow(mask->inputShield))
			DestroyWindow(mask->inputShield);
		if (mask->visual && IsWindow(mask->visual))
			DestroyWindow(mask->visual);
	}
	m_masks.clear();
}

void PLSWinGlobalOverlayController::syncAll()
{
	for (const auto &mask : m_masks)
		syncMask(*mask);
	syncStepWindow();
}

void PLSWinGlobalOverlayController::syncMask(MaskWindow &mask)
{
	if (!isUsableHost(mask.host)) {
		if (mask.inputShield && IsWindow(mask.inputShield))
			ShowWindow(mask.inputShield, SW_HIDE);
		if (mask.visual && IsWindow(mask.visual))
			ShowWindow(mask.visual, SW_HIDE);
		return;
	}

	const HWND owner = hostWindowId(mask.host);
	RECT visualRect = {};
	if (!getVisibleWindowRect(owner, visualRect)) {
		warnWin32Failure("GetWindowRect");
		return;
	}
	// DWM's extended frame bounds exclude the invisible resize border. The input shield
	// must cover the regular window rect so edge dragging cannot reach the host window.
	RECT inputRect = {};
	if (!GetWindowRect(owner, &inputRect)) {
		warnWin32Failure("GetWindowRect input shield");
		return;
	}

	const int width = visualRect.right - visualRect.left;
	const int height = visualRect.bottom - visualRect.top;
	if (width <= 0 || height <= 0)
		return;
	const int inputWidth = inputRect.right - inputRect.left;
	const int inputHeight = inputRect.bottom - inputRect.top;
	if (inputWidth <= 0 || inputHeight <= 0)
		return;

	HWND zOrderAnchor = owner;
	if (QWidget *modal = QApplication::activeModalWidget()) {
		const HWND modalWindow = hostWindowId(modal);
		if (modalWindow && IsWindow(modalWindow))
			zOrderAnchor = modalWindow;
	}

	SetWindowPos(mask.visual, zOrderAnchor, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);
	SetWindowPos(mask.inputShield, mask.visual, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);

	const bool drawHighlightBorder = mask.host == m_highlightRectOwner;
	const bool drawSecondaryHighlightBorder = mask.host == m_highlightOwner;
	if (!updateLayer(mask.visual, visualRect, kVisualMaskAlpha, m_highlightRect, m_secondaryHighlightRect, drawHighlightBorder, drawSecondaryHighlightBorder, 0, kStepButtonCornerRadius))
		return;
	updateLayer(mask.inputShield, inputRect, kInputShieldAlpha, {}, {}, false, false, 0, 0);
}

bool PLSWinGlobalOverlayController::updateLayer(HWND hwnd, const RECT &rect, BYTE alpha, const QRect &highlightRect, const QRect &secondaryHighlightRect, bool drawHighlightBorder,
						bool drawSecondaryHighlightBorder, int highlightCornerRadius, int secondaryHighlightCornerRadius)
{
	const int width = rect.right - rect.left;
	const int height = rect.bottom - rect.top;
	if (!hwnd || width <= 0 || height <= 0)
		return false;

	HDC screenDc = GetDC(nullptr);
	HDC memoryDc = CreateCompatibleDC(screenDc);
	if (!screenDc || !memoryDc) {
		if (memoryDc)
			DeleteDC(memoryDc);
		if (screenDc)
			ReleaseDC(nullptr, screenDc);
		warnWin32Failure("CreateCompatibleDC");
		return false;
	}

	BITMAPINFO bitmapInfo = {};
	bitmapInfo.bmiHeader.biSize = sizeof(bitmapInfo.bmiHeader);
	bitmapInfo.bmiHeader.biWidth = width;
	bitmapInfo.bmiHeader.biHeight = -height;
	bitmapInfo.bmiHeader.biPlanes = 1;
	bitmapInfo.bmiHeader.biBitCount = 32;
	bitmapInfo.bmiHeader.biCompression = BI_RGB;

	void *bits = nullptr;
	HBITMAP bitmap = CreateDIBSection(screenDc, &bitmapInfo, DIB_RGB_COLORS, &bits, nullptr, 0);
	if (!bitmap || !bits) {
		if (bitmap)
			DeleteObject(bitmap);
		DeleteDC(memoryDc);
		ReleaseDC(nullptr, screenDc);
		warnWin32Failure("CreateDIBSection");
		return false;
	}

	const QColor maskColor = alpha == kVisualMaskAlpha ? pls_theme_get_color(QStringLiteral("--black3"), QColor(0, 0, 0)) : QColor(0, 0, 0);
	const uint32_t maskPixel = (static_cast<uint32_t>(alpha) << 24) | (static_cast<uint32_t>(maskColor.red()) << 16) | (static_cast<uint32_t>(maskColor.green()) << 8) |
				   static_cast<uint32_t>(maskColor.blue());
	auto *pixels = static_cast<uint32_t *>(bits);
	std::fill_n(pixels, static_cast<size_t>(width) * static_cast<size_t>(height), maskPixel);
	if (alpha == kVisualMaskAlpha) {
		const QRect hostRect(rect.left, rect.top, width, height);
		struct Highlight {
			const QRect &rect;
			bool drawBorder;
			int cornerRadius;
		};
		const Highlight highlights[] = {{highlightRect, drawHighlightBorder, highlightCornerRadius}, {secondaryHighlightRect, drawSecondaryHighlightBorder, secondaryHighlightCornerRadius}};
		for (const auto &highlight : highlights) {
			const QRect lighterRect = highlight.rect.intersected(hostRect);
			if (!lighterRect.isValid())
				continue;

			const int left = lighterRect.left() - rect.left;
			const int top = lighterRect.top() - rect.top;
			const int right = lighterRect.right() - rect.left;
			const int bottom = lighterRect.bottom() - rect.top;
			const uint32_t lighterPixel = static_cast<uint32_t>(kHighlightMaskAlpha) << 24;
			const QColor borderColor = pls_theme_get_color(QStringLiteral("--primary_lighter"), QColor(0xef, 0xfc, 0x35));
			const uint32_t borderPixel = (static_cast<uint32_t>(borderColor.alpha()) << 24) | (static_cast<uint32_t>(borderColor.red()) << 16) |
						     (static_cast<uint32_t>(borderColor.green()) << 8) | static_cast<uint32_t>(borderColor.blue());
			const int highlightWidth = lighterRect.width();
			const int highlightHeight = lighterRect.height();
			const int borderWidth = std::min(kHighlightBorderWidth, std::min(highlightWidth, highlightHeight));
			for (int y = top; y <= bottom; ++y) {
				for (int x = left; x <= right; ++x) {
					if (!isInsideRoundedRect(x - left, y - top, highlightWidth, highlightHeight, highlight.cornerRadius))
						continue;

					const size_t pixelIndex = static_cast<size_t>(y) * static_cast<size_t>(width) + x;
					pixels[pixelIndex] = lighterPixel;
					if (!highlight.drawBorder)
						continue;

					const int localX = x - left;
					const int localY = y - top;
					const bool insideInner = localX >= borderWidth && localY >= borderWidth && localX < highlightWidth - borderWidth && localY < highlightHeight - borderWidth &&
								 isInsideRoundedRect(localX - borderWidth, localY - borderWidth, highlightWidth - borderWidth * 2, highlightHeight - borderWidth * 2,
										     highlight.cornerRadius - borderWidth);
					if (!insideInner)
						pixels[pixelIndex] = borderPixel;
				}
			}
		}
	}

	const HGDIOBJ previous = SelectObject(memoryDc, bitmap);
	POINT destination = {rect.left, rect.top};
	POINT source = {0, 0};
	SIZE size = {width, height};
	BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
	const BOOL updated = UpdateLayeredWindow(hwnd, screenDc, &destination, &size, memoryDc, &source, 0, &blend, ULW_ALPHA);

	SelectObject(memoryDc, previous);
	DeleteObject(bitmap);
	DeleteDC(memoryDc);
	ReleaseDC(nullptr, screenDc);

	if (!updated) {
		warnWin32Failure("UpdateLayeredWindow");
		return false;
	}

	return true;
}

void PLSWinGlobalOverlayController::warnWin32Failure(const char *operation)
{
	PLS_INFO("PLSWinGlobalOverlayController", "%s failed with error %lu", operation, GetLastError());
}
#endif
