/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once
#include "interaction_def.h"
#include "interaction_main.h"
#if defined(_WIN32)
#include "interaction_main_win.h"
#elif defined(__APPLE__)
#include "interaction_main_mac.h"
#endif
#include <obs-module.h>
#include <obs.hpp>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

class BrowserInteractionMain;

using InteractionFunc = std::function<void(INTERACTION_PTR)>;

struct BrowserSource;
class InteractionDelegate {
public:
	InteractionDelegate(BrowserSource *bs);
	virtual ~InteractionDelegate() = default;

	obs_source_t *source = nullptr;
	OBSWeakSource weak_source;
	BrowserSource *browser_source = nullptr;

	INTERACTION_PTR interaction_ui;
	std::atomic_bool is_interaction_showing = false;
	std::atomic_bool is_interaction_reshow = false;
	std::atomic_bool is_interaction_destroying = false;

	// reference_source keeps the source alive while the display draw callback is registered.
	// The display is created from video Tick and cleared before source destruction.
	obs_source_t *reference_source = nullptr;
	obs_display_t *interaction_display = nullptr;
	// Accessed from the UI and graphics threads. True also covers an in-flight CreateDisplay().
	std::atomic_bool interaction_display_exists = false;
	int display_cx = 0;
	int display_cy = 0;

	void ShowInteraction(bool show);
	bool IsInteractionShowing() const;
	WindowHandle GetTopHwnd() const;
	void DestroyInteraction();
	void ExecuteOnInteraction(InteractionFunc func, bool async = false);
	void RefreshInteractionDarkMode(bool dark_mode);
	void PostInteractionTitle();
	void CheckInteractionShowing();
	void CreateInteractionUI();
	void SetInteractionInfo(int source_width, int source_height,
				CefRefPtr<CefBrowser> cefBrowser);

	// Invoked from video render thread.
	void OnInteractionShow(WindowHandle hWnd);
	void OnInteractionHide(WindowHandle hWnd);
	bool CreateDisplay(WindowHandle hWnd, int cx, int cy);

	// Must be invoked on the graphics thread.
	void ClearDisplay();

	static void OpenPrismInteractionProc(void *data, calldata_t *params);
	static void SourceRenamed(void *data, calldata_t *pr);
	static void DrawPreview(void *data, uint32_t cx, uint32_t cy);
	static void OnModuleLoad();
	static void OnModuleUnload();

private:
	static std::string m_title;
};
