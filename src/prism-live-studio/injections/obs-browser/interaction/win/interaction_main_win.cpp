// Portions of this file are adapted from CEF sample code.
// Copyright (c) 2015 The Chromium Embedded Framework Authors. All rights
// reserved. Use of these portions is governed by the BSD-style license in
// LICENSE. See NOTICE.txt for upstream references.

#include "interaction_main_win.h"
#include "browser-client.hpp"
#include "interaction_hdc.hpp"
#include "interaction_window_helper.h"
#include <util/util.hpp>
#include <util/platform.h>
#include <util/config-file.h>
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <dwmapi.h>

#pragma comment(lib, "Comctl32.lib")
#pragma comment(lib, "Dwmapi.lib")
#pragma comment(lib, "Imm32.lib")
#pragma comment(lib, "WinMM.lib")

// Need DPI scale
#define INTERACTION_DEFAULT_CX 664
#define INTERACTION_DEFAULT_CY 562
#define INTERACTION_SIZE_IGNORE 400
#define INTERACTION_MIN_CX 50
#define INTERACTION_MIN_CY 50
#define INTERACTION_MAX_CX 7680
#define INTERACTION_MAX_CY 4320
#define VIEW_MARGIN 10

#define NORMAL_BK_COLOR 0X272727
#define RESIZING_DELAY_KEEP 300 // ms
#define RESIZING_DELAY_END 100  // ms

#define INTERACTION_CLASS_MAIN L"PrismInteractionClassName_Main"
#define PRISM_ICON "images/PRISMLiveStudio.ico"

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE_BEFORE_20H1
#define DWMWA_USE_IMMERSIVE_DARK_MODE_BEFORE_20H1 19
#endif

//-------------------------------------------------------
HWND BrowserInteractionMainWin::prism_main = NULL;
HICON BrowserInteractionMainWin::interaction_icon = NULL;

namespace {
using AdjustWindowRectExForDpiProc = BOOL(WINAPI *)(LPRECT, DWORD, BOOL,
									DWORD, UINT);

bool AdjustInteractionWindowRect(HWND hWnd, RECT &rect, float dpi)
{
	if (!::IsWindow(hWnd)) {
		return false;
	}

	const DWORD style = static_cast<DWORD>(
		::GetWindowLongPtr(hWnd, GWL_STYLE));
	const DWORD ex_style = static_cast<DWORD>(
		::GetWindowLongPtr(hWnd, GWL_EXSTYLE));
	const UINT dpi_value = static_cast<UINT>(dpi * 96.0f);

	static AdjustWindowRectExForDpiProc adjust_window_rect_for_dpi =
		reinterpret_cast<AdjustWindowRectExForDpiProc>(GetProcAddress(
			GetModuleHandle(L"user32.dll"), "AdjustWindowRectExForDpi"));

	if (adjust_window_rect_for_dpi &&
	    adjust_window_rect_for_dpi(&rect, style, FALSE, ex_style, dpi_value)) {
		return true;
	}

	return !!AdjustWindowRectEx(&rect, style, FALSE, ex_style);
}

SIZE GetInteractionWindowSize(HWND hWnd, int client_cx, int client_cy,
				       float dpi)
{
	RECT rect = {0, 0, LogicalToDevice(client_cx, dpi),
		     LogicalToDevice(client_cy, dpi)};
	(void)AdjustInteractionWindowRect(hWnd, rect, dpi);
	return {RectWidth(rect), RectHeight(rect)};
}

SIZE GetInteractionWindowSizeFromDevicePixels(HWND hWnd, int client_cx,
							       int client_cy, float dpi)
{
	RECT rect = {0, 0, client_cx, client_cy};
	(void)AdjustInteractionWindowRect(hWnd, rect, dpi);
	return {RectWidth(rect), RectHeight(rect)};
}

void ApplyInteractionDarkMode(HWND hWnd, bool dark_mode_enabled)
{
	BOOL dark_mode = dark_mode_enabled ? TRUE : FALSE;
	if (FAILED(DwmSetWindowAttribute(
			hWnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark_mode,
			sizeof(dark_mode)))) {
		DwmSetWindowAttribute(hWnd,
				      DWMWA_USE_IMMERSIVE_DARK_MODE_BEFORE_20H1,
				      &dark_mode, sizeof(dark_mode));
	}

	::SetWindowPos(hWnd, NULL, 0, 0, 0, 0,
		       SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
			       SWP_NOACTIVATE | SWP_FRAMECHANGED);
	::RedrawWindow(hWnd, NULL, NULL,
		       RDW_FRAME | RDW_INVALIDATE | RDW_UPDATENOW);
}

} // namespace

void BrowserInteractionMainWin::RegisterClassName()
{
	config_t *config = obs_frontend_get_app_config();
	if (config) {
		const int cx = (int)config_get_int(config, "InteractionWindow", "cx");
		const int cy = (int)config_get_int(config, "InteractionWindow", "cy");
		if (cx >= INTERACTION_MIN_CX && cx <= INTERACTION_MAX_CX && cy >= INTERACTION_MIN_CY &&
		    cy <= INTERACTION_MAX_CY) {
			WindowHelper::SetWindowSize({cx, cy});
		}
	}

	char *path = obs_module_file(PRISM_ICON);
	if (path) {
		interaction_icon = (HICON)LoadImageA(
			NULL, // hInstance must be NULL when loading from a file
			path, // the icon file name
			IMAGE_ICON, // specifies that the file is an icon
			0, // width of the image (we'll specify default later on)
			0,                // height of the image
			LR_LOADFROMFILE | // we want to load a file (as opposed to a resource)
				LR_DEFAULTSIZE | // default metrics based on the type (IMAGE_ICON, 32x32)
				LR_SHARED // let the system release the handle when it's no longer used
		);

		if (!interaction_icon)
			blog(LOG_WARNING, "[obs-browser]: Failed to load interaction icon from '%s'", path);
		bfree(path);
		path = NULL;
	} else {
		blog(LOG_WARNING, "[obs-browser]: Interaction icon is unavailable");
	}

	if (!RegisterInteractionClass(INTERACTION_CLASS_MAIN,
				      InteractionMainProc, interaction_icon)) {
		assert(false);
		blog(LOG_ERROR,
		     "Failed to register class for interaction main. error:%u",
		     GetLastError());
	}
}

void BrowserInteractionMainWin::UnregisterClassName()
{
	::UnregisterClass(INTERACTION_CLASS_MAIN, GetModuleHandle(NULL));

	if (interaction_icon) {
		DestroyIcon(interaction_icon);
		interaction_icon = NULL;
	}
}

LRESULT CALLBACK BrowserInteractionMainWin::InteractionMainProc(HWND hWnd,
								UINT message,
								WPARAM wParam,
								LPARAM lParam)
{
	HOOK_MOUSE_EVENT(hWnd, message);

	BrowserInteractionMainWin *self =
		GetUserDataPtr<BrowserInteractionMainWin *>(hWnd);

	switch (message) {
	case WM_CLOSE:
		if (self && !self->ShouldClose()) {
			blog(LOG_INFO,
			     "UI: [UI STEP] User close interaction by taskbar.");
			self->OnCloseButton();
			return false;
		}
		break;

	case WM_DESTROY:
		if (self) {
			self->OnDestroy();
		}
		break;

	case WM_INTERACTION_SET_TITLE:
		if (self) {
			self->OnSetTitle(wParam, lParam);
		}
		break;

	case WM_SIZING:
		if (self) {
			self->OnSizing();
		}
		break;

	case WM_ENTERSIZEMOVE:
		if (self) {
			self->previous_size = {-1, -1};
		}
		break;

	case WM_SYSCOMMAND:
		if (CefCurrentlyOn(TID_UI)) {
			const WPARAM command = wParam & 0xFFF0;
			if (command == SC_MOVE || command == SC_SIZE) {
				// Keep browser sources updating during the native move/resize loop.
				CefScopedSetNestableTasksAllowed allowed;
				return DefWindowProc(hWnd, message, wParam, lParam);
			}
		}
		break;

	case WM_SIZE:
		if (self) {
			self->OnSize();
		}
		break;

	case WM_GETMINMAXINFO:
		if (self) {
			self->OnGetMinMaxInfo(lParam);
		}
		break;

	case WM_ERASEBKGND:
		return TRUE;

	case WM_PAINT:
		if (self) {
			self->OnPaint();
		}
		break;

	case WM_DPICHANGED:
		if (self) {
			self->OnDpiChanged(wParam, lParam);
		}
		break;

	case WM_SETFOCUS:
		if (self) {
			::SetFocus(self->view_wnd.hwnd_);
		}
		break;

	case WM_SHOWWINDOW:
		if (wParam) {
			blog(LOG_INFO, "[obs-browser]: Interaction window shown");
		}
		break;
	}

	return DefWindowProc(hWnd, message, wParam, lParam);
}

//------------------------------------------------------------------------
BrowserInteractionMainWin::BrowserInteractionMainWin(SOURCE_HANDLE src)
	: BrowserInteractionMain(src), view_wnd(*this)
{
	view_wnd.ResetInteraction();
}

BrowserInteractionMainWin::~BrowserInteractionMainWin()
{
	assert(!::IsWindow(hWnd));
	if (::IsWindow(hWnd)) {
		should_close = true;
		::PostMessage(
			hWnd, WM_CLOSE, NULL,
			NULL); // Here we'd better use PostMessage instead of SendMessage to avoid deadlock.

		Sleep(200); // For waiting PostMessage be done

		blog(LOG_ERROR, "Interaction is not destroied ! title:%s",
		     m_utf8_title.c_str());
		assert(false);
	}
}

void BrowserInteractionMainWin::CreateInteractionUI()
{
	DCHECK(CefCurrentlyOn(TID_UI));

	if (should_close)
		return;
	assert(false == should_close);
	if (::IsWindow(hWnd)) {
		return;
	}

	hWnd = ::CreateWindowEx(0, INTERACTION_CLASS_MAIN, L"",
				WS_CAPTION | WS_SYSMENU | WS_THICKFRAME |
					WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
				0,
				0, 0, 0, prism_main, NULL, GetModuleHandle(NULL),
				NULL);

	if (!::IsWindow(hWnd)) {
		blog(LOG_ERROR,
		     "Failed to create interaction main window. error:%u",
		     GetLastError());

		assert(false);
		return;
	}

	ApplyInteractionDarkMode(hWnd,
				 InteractionManager::Instance()->EffectiveDarkMode());

	blog(LOG_INFO, "Interaction is created. title:%s",
	     m_utf8_title.c_str());

	::SetWindowLongPtr(hWnd, GWLP_USERDATA, (LONG_PTR)this);

	view_wnd.Create(hWnd);

	float dpi = GetWindowScaleFactor(hWnd);
	this->SetWindowSize(0, 0, dpi);

	::ShowWindow(hWnd, SW_HIDE);

	window_created = true;
}

void BrowserInteractionMainWin::WaitDestroyInteractionUI()
{
	DCHECK(CefCurrentlyOn(TID_UI));

	should_close = true;
	if (::IsWindow(hWnd)) {
		::SendMessage(hWnd, WM_CLOSE, NULL, NULL);
	}
}

void BrowserInteractionMainWin::ShowInteractionUI(bool show)
{
	DCHECK(CefCurrentlyOn(TID_UI));

	if (!::IsWindow(hWnd)) {
		return;
	}

	view_wnd.ResetInteraction();
	if (show) {
		ShowUI();
	} else {
		::ShowWindow(hWnd, SW_HIDE);
	}
}

void BrowserInteractionMainWin::UpdateDarkMode(bool dark_mode)
{
	if (::IsWindow(hWnd))
		ApplyInteractionDarkMode(hWnd, dark_mode);
}

void BrowserInteractionMainWin::BringUIToTop()
{
	DCHECK(CefCurrentlyOn(TID_UI));

	if (!::IsWindow(hWnd)) {
		return;
	}

	::ShowWindow(hWnd, SW_HIDE);

	// Match OBS behavior when reopening an existing interaction window:
	// preserve only a saved size whose width and height are both greater than
	// the ignore threshold; otherwise restore the default size.
	float dpi = GetWindowScaleFactor(hWnd);
	RECT wrc;
	GetWindowRect(hWnd, &wrc);
	SetWindowSize(wrc.left, wrc.top, dpi);

	if (::IsWindow(prism_main)) {
		MovePosition();
	}

	// Firstly bring to top, then show window
	BringWndToTop(hWnd);

	::ShowWindow(hWnd, SW_SHOW);
}

void BrowserInteractionMainWin::SetInteractionInfo(
	int source_width, int source_height, CefRefPtr<CefBrowser> cefBrowser)
{
	DCHECK(CefCurrentlyOn(TID_UI));

	view_wnd.source_cx_ = source_width;
	view_wnd.source_cy_ = source_height;
	view_wnd.browser_ = cefBrowser;
}

void BrowserInteractionMainWin::GetInteractionInfo(
	int &source_width, int &source_height,
	CefRefPtr<CefBrowser> &cefBrowser)
{
	DCHECK(CefCurrentlyOn(TID_UI));

	source_width = view_wnd.source_cx_;
	source_height = view_wnd.source_cy_;
	cefBrowser = view_wnd.browser_;
}

void BrowserInteractionMainWin::OnImeCompositionRangeChanged(
	CefRefPtr<CefBrowser> browser, const CefRange &selection_range,
	const CefRenderHandler::RectList &character_bounds)
{
	DCHECK(CefCurrentlyOn(TID_UI));
	view_wnd.OnImeCompositionRangeChanged(browser, selection_range,
					      character_bounds);
}

bool BrowserInteractionMainWin::GetScreenPoint(CefRefPtr<CefBrowser> browser,
					       int viewX, int viewY,
					       int &screenX, int &screenY)
{
	auto hWnd = GetInteractionView();
	if (::IsWindow(hWnd)) {
		int source_cx_;
		int source_cy_;
		CefRefPtr<CefBrowser> cefBrowser;
		GetInteractionInfo(source_cx_, source_cy_,
						cefBrowser);

		RECT rc;
		GetClientRect(hWnd, &rc);

		int left, top;
		float scale;
		GetScaleAndCenterPos(source_cx_, source_cy_, RectWidth(rc),
				     RectHeight(rc), left, top, scale);

		float clientX = left + float(viewX) * scale;
		float clientY = top + float(viewY) * scale;

		POINT screen_pt = {static_cast<LONG>(clientX),
				   static_cast<LONG>(clientY)};
		::ClientToScreen(hWnd, &screen_pt);

		screenX = screen_pt.x;
		screenY = screen_pt.y;

		return true;
	}

	return false;
}

bool BrowserInteractionMainWin::OnCursorChange(
	CefRefPtr<CefBrowser> browser, CefCursorHandle cursor,
	cef_cursor_type_t type, const CefCursorInfo &custom_cursor_info)
{
	auto hWnd = GetInteractionView();
	if (::IsWindow(hWnd) && ::IsWindowVisible(hWnd)) {
		SetClassLongPtr(
			hWnd, GCLP_HCURSOR,
			static_cast<LONG>(reinterpret_cast<LONG_PTR>(cursor)));
		SetCursor(cursor);
		return true;
	}
	return false;
}

void BrowserInteractionMainWin::PostWindowTitle(const char *str)
{
	if (str && ::IsWindow(hWnd)) {
		// Note : remember to free memory in handler
		::PostMessage(hWnd, WM_INTERACTION_SET_TITLE,
			      (WPARAM)bstrdup(str), 0);
	}
}

void BrowserInteractionMainWin::PostDestroyInteractionUI()
{
	should_close = true;
	if (::IsWindow(hWnd)) {
		::PostMessage(hWnd, WM_CLOSE, NULL, NULL);
	}
}

WindowHandle BrowserInteractionMainWin::GetInteractionView()
{
	if (window_created) {
		return view_wnd.hwnd_;
	} else {
		return NULL;
	}
}

WindowHandle BrowserInteractionMainWin::GetInteractionMain()
{
	if (window_created) {
		return hWnd;
	} else {
		return NULL;
	}
}

bool BrowserInteractionMainWin::IsResizing()
{
	DWORD current = timeGetTime();
	DWORD previous = previous_resize_time;

	if (current <= previous) {
		return true;
	}

	DWORD space = current - previous;
	if (space > RESIZING_DELAY_KEEP) {
		return false;
	} else {
		if (::GetAsyncKeyState(VK_LBUTTON)) {
			return true;
		} else {
			if (space <= RESIZING_DELAY_END) {
				return true;
			} else {
				return false;
			}
		}
	}
}

void BrowserInteractionMainWin::OnDestroy()
{
	hWnd = NULL;
	window_created = false;

	blog(LOG_INFO, "Interaction is destroied. title:%s",
	     m_utf8_title.c_str());
}

void BrowserInteractionMainWin::OnPaint()
{
	PAINTSTRUCT ps;
	BeginPaint(hWnd, &ps);

	{
		RECT rc;
		GetClientRect(hWnd, &rc);

		DoubleBufferHDC memdc(ps.hdc, rc);

		FillSolidRect(memdc.canvas_hdc, &rc, NORMAL_BK_COLOR);
	}

	EndPaint(hWnd, &ps);
}

void BrowserInteractionMainWin::OnSizing()
{
	RECT rc;
	GetClientRect(hWnd, &rc);

	int new_cx = RectWidth(rc);
	int new_cy = RectHeight(rc);

	if (new_cx != previous_size.cx || new_cy != previous_size.cy) {
		previous_size = {new_cx, new_cy};
		previous_resize_time = timeGetTime();
	}
}

void BrowserInteractionMainWin::OnSize()
{
	SaveUserSize();
	UpdateLayout();
}

void BrowserInteractionMainWin::OnGetMinMaxInfo(LPARAM lParam)
{
	float dpi = GetWindowScaleFactor(hWnd);

	MINMAXINFO *lpMMI = (MINMAXINFO *)lParam;

	const SIZE min_size = GetInteractionWindowSize(
		hWnd, INTERACTION_MIN_CX, INTERACTION_MIN_CY, dpi);
	const SIZE max_size = GetInteractionWindowSize(
		hWnd, INTERACTION_MAX_CX, INTERACTION_MAX_CY, dpi);

	lpMMI->ptMinTrackSize.x = min_size.cx;
	lpMMI->ptMinTrackSize.y = min_size.cy;

	lpMMI->ptMaxTrackSize.x = max_size.cx;
	lpMMI->ptMaxTrackSize.y = max_size.cy;
}

void BrowserInteractionMainWin::OnDpiChanged(WPARAM, LPARAM lParam)
{
	RECT *rect = reinterpret_cast<RECT *>(lParam);
	SetWindowPos(hWnd, NULL, rect->left, rect->top, RectWidth(*rect),
		     RectHeight(*rect), SWP_NOZORDER);
}

void BrowserInteractionMainWin::OnSetTitle(WPARAM wParam, LPARAM lParam)
{
	char *title = (char *)wParam;
	if (!title) {
		assert(false);
		return;
	}

	m_utf8_title = title;
	bfree(title);

	::SetWindowTextW(hWnd,
			 TransUtf8ToUnicode(m_utf8_title.c_str()).c_str());
}

void BrowserInteractionMainWin::OnCloseButton()
{
	// Handle this request in BrowserSource::Tick()
	InteractionManager::Instance()->RequestHideInteraction(m_source);
}

bool BrowserInteractionMainWin::ShouldClose()
{
	return should_close;
}

void BrowserInteractionMainWin::SaveUserSize()
{
	if (!IsFocusInWnd(hWnd)) {
		return;
	}

	float dpi = GetWindowScaleFactor(hWnd);
	if (dpi < 1.0) {
		return;
	}

	// Keep the existing InteractionWindow configuration in logical client
	// dimensions. The native frame is added by SetWindowSize().
	RECT rc;
	GetClientRect(hWnd, &rc);

	int cx = (float)RectWidth(rc) / dpi;
	int cy = (float)RectHeight(rc) / dpi;

	if (cx < INTERACTION_MIN_CX) {
		cx = INTERACTION_MIN_CX;
	}

	if (cy < INTERACTION_MIN_CY) {
		cy = INTERACTION_MIN_CY;
	}

	WindowHelper::SetWindowSize({cx, cy});
	if (config_t *config = obs_frontend_get_app_config()) {
		config_set_int(config, "InteractionWindow", "cx", cx);
		config_set_int(config, "InteractionWindow", "cy", cy);
	}
}

void BrowserInteractionMainWin::UpdateLayout()
{
	if (!::IsWindow(view_wnd.hwnd_)) {
		return;
	}

	float dpi = GetWindowScaleFactor(hWnd);

	RECT rc;
	GetClientRect(hWnd, &rc);

	int view_left = LogicalToDevice(VIEW_MARGIN, dpi);
	int view_top = LogicalToDevice(VIEW_MARGIN, dpi);
	int view_right = rc.right - LogicalToDevice(VIEW_MARGIN, dpi);
	int view_bottom = rc.bottom - LogicalToDevice(VIEW_MARGIN, dpi);

	HDWP hdwp = BeginDeferWindowPos(1);
	hdwp = DeferWindowPos(hdwp, view_wnd.hwnd_, NULL, view_left, view_top,
			      view_right - view_left, view_bottom - view_top,
			      SWP_NOACTIVATE | SWP_NOZORDER);
	EndDeferWindowPos(hdwp);
}

void BrowserInteractionMainWin::ShowUI()
{
	// from hide to show, set user's size
	if (!::IsWindowVisible(hWnd)) {
		float dpi = GetWindowScaleFactor(hWnd);

		RECT wrc;
		GetWindowRect(hWnd, &wrc);

		SetWindowSize(wrc.left, wrc.top, dpi);
	}

	// update position with main dialog
	assert(::IsWindow(prism_main));
	if (::IsWindow(prism_main)) {
		MovePosition();
	}

	::RedrawWindow(view_wnd.hwnd_, NULL, NULL, RDW_INTERNALPAINT);

	// Firstly bring to top, then show window
	BringWndToTop(hWnd);

	::ShowWindow(hWnd, SW_SHOW);
	ApplyInteractionDarkMode(hWnd,
				 InteractionManager::Instance()->EffectiveDarkMode());
}

void BrowserInteractionMainWin::MovePosition()
{
	RECT prc;
	GetWindowRect(prism_main, &prc);
	float pdpi = GetWindowScaleFactor(prism_main);

	RECT rc;
	GetClientRect(hWnd, &rc);
	float dpi = GetWindowScaleFactor(hWnd);

	/*
	NOTE:
	Here when to calculate new position of interaction aligement with PRISM's main dialog, we should consider their dpi values are different.
	So, we should transform interaction's resolution to match PRISM's while getting its new lef/top.
	But we should use interaction's current resolution while moving its position, because it can receive WM_DPICHANGED later for resizing.
	*/

	int best_client_cx;
	int best_client_cy;
	if (pdpi > 0.f && dpi > 0.f) {
		best_client_cx = (float)RectWidth(rc) * (pdpi / dpi);
		best_client_cy = (float)RectHeight(rc) * (pdpi / dpi);
	} else {
		best_client_cx = RectWidth(rc);
		best_client_cy = RectHeight(rc);
	}
	const SIZE best_window_size = GetInteractionWindowSizeFromDevicePixels(
		hWnd, best_client_cx, best_client_cy, dpi);

	int left = prc.left + (RectWidth(prc) - best_window_size.cx) / 2;
	int top = prc.top + (RectHeight(prc) - best_window_size.cy) / 2;

	bool top_checked = false;
	HMONITOR monitor = MonitorFromWindow(prism_main, MONITOR_DEFAULTTONULL);
	if (monitor) {
		MONITORINFOEX mi = {};
		mi.cbSize = sizeof(mi);
		if (GetMonitorInfo(monitor, &mi)) {
			top_checked = true;
			if (top < mi.rcMonitor.top) {
				top = mi.rcMonitor.top;
			}
		}
	}

	if (!top_checked) {
		if (top < prc.top) {
			top = prc.top;
		}
	}

	::MoveWindow(hWnd, left, top, best_window_size.cx,
		     best_window_size.cy, TRUE);
}

void BrowserInteractionMainWin::SetWindowSize(int left, int top, float dpi)
{
	const WindowSize default_size = {
		INTERACTION_DEFAULT_CX, INTERACTION_DEFAULT_CY};
	const WindowSize window_size =
		WindowHelper::GetWindowSize().width > INTERACTION_SIZE_IGNORE &&
				WindowHelper::GetWindowSize().height > INTERACTION_SIZE_IGNORE
			? WindowHelper::GetWindowSize()
			: default_size;
	const SIZE adjusted_size = GetInteractionWindowSize(
		hWnd, window_size.width, window_size.height, dpi);

	::MoveWindow(hWnd, left, top, adjusted_size.cx, adjusted_size.cy, TRUE);
}
