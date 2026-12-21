// Portions of this file are adapted from CEF sample code.
// Copyright (c) 2015 The Chromium Embedded Framework Authors. All rights
// reserved. Use of these portions is governed by the BSD-style license in
// LICENSE. See NOTICE.txt for upstream references.

/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once
#include "interaction_def.h"
#include "interaction_main.h"
#include "interaction_util_win.hpp"
#include "interaction_manager.h"
#include "interaction_view_win.h"
#include <obs-data.h>
#include <memory>

using namespace interaction;

class BrowserClient;
class BrowserInteractionMainWin : public BrowserInteractionMain {
public:
	static HWND prism_main;
	static HICON interaction_icon;

	static void RegisterClassName();
	static void UnregisterClassName();

	BrowserInteractionMainWin(SOURCE_HANDLE src);
	virtual ~BrowserInteractionMainWin();

	// Warning : Should be invoked in CEF's main thread
	void CreateInteractionUI() override;
	void WaitDestroyInteractionUI() override;
	void ShowInteractionUI(bool show) override;
	void BringUIToTop() override;
	void UpdateDarkMode(bool dark_mode);
	void SetInteractionInfo(int source_width, int source_height,
				CefRefPtr<CefBrowser> cefBrowser) override;
	void GetInteractionInfo(int &source_width, int &source_height,
				CefRefPtr<CefBrowser> &cefBrowser) override;
	void OnImeCompositionRangeChanged(
		CefRefPtr<CefBrowser> browser, const CefRange &selection_range,
		const CefRenderHandler::RectList &character_bounds) override;
	bool GetScreenPoint(CefRefPtr<CefBrowser> browser, int viewX, int viewY,
			    int &screenX, int &screenY) override;

	bool OnCursorChange(CefRefPtr<CefBrowser> browser,
			    CefCursorHandle cursor, cef_cursor_type_t type,
			    const CefCursorInfo &custom_cursor_info) override;

	// Can be invoked out of CEF's main thread
	void PostWindowTitle(const char *str) override;
	void PostDestroyInteractionUI() override;
	WindowHandle GetInteractionView() override;
	WindowHandle GetInteractionMain() override;
	bool IsResizing() override;

protected:
	static LRESULT CALLBACK InteractionMainProc(HWND hWnd, UINT message,
						    WPARAM wParam,
						    LPARAM lParam);

	void OnDestroy();
	void OnPaint();
	void OnSizing();
	void OnSize();
	void OnGetMinMaxInfo(LPARAM lParam);
	void OnDpiChanged(WPARAM wParam, LPARAM lParam);
	void OnSetTitle(WPARAM wParam, LPARAM lParam);
	void OnCloseButton();

	bool ShouldClose();
	void SaveUserSize();
	void UpdateLayout();
	void ShowUI();
	void MovePosition();
	void SetWindowSize(int left, int top, float dpi);

private:
	// We won't destroy window during browser source's lifetime
	bool should_close = false;

	// Set true after creating UI.
	// Because there is no lock for create/read interaction's HWND, so we won't return its HWND until finishing creating UI.
	bool window_created = false;

	// Manage logic about resizing.
	// While resizing window and d3d render, UI will flick. As before, we will stop d3d render for interaction while resizing.
	SIZE previous_size = {0, 0};
	volatile DWORD previous_resize_time = 0;

	HWND hWnd = NULL;

	InteractionViewWin view_wnd;
};
