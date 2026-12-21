/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "interaction_delegate.h"
#include "obs-browser-source.hpp"
#include "interaction_window_helper.h"
#include <util/threading.h>
#ifdef _WIN32
#include "interaction_main_win.h"
#include "interaction_manager.h"
#include "interaction_view_win.h"
#endif
#if defined(_WIN32) || defined(ENABLE_BROWSER_QT_LOOP)
#include <qthread.h>
#include <qapplication.h>
#endif

std::string InteractionDelegate::m_title = {};

namespace {
void ClearInteractionDisplayTask(void *data)
{
	auto *interaction_delegate = static_cast<InteractionDelegate *>(data);
	interaction_delegate->ClearDisplay();
}

#ifndef ENABLE_BROWSER_QT_LOOP
void WaitForInteractionTask(os_event_t *finishedEvent)
{
#ifdef _WIN32
	if (qApp && QThread::currentThread() == qApp->thread()) {
		const HANDLE finishedHandle = reinterpret_cast<HANDLE>(finishedEvent);
		for (;;) {
			const DWORD result = MsgWaitForMultipleObjectsEx(1, &finishedHandle, INFINITE, QS_SENDMESSAGE, MWMO_INPUTAVAILABLE);
			if (result == WAIT_OBJECT_0) {
				return;
			}
			if (result != WAIT_OBJECT_0 + 1) {
				break;
			}

			// CEF may synchronously message the main window while closing.
			// Dispatch sent messages without removing queued close/deletion work.
			MSG message = {};
			PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
		}
	}
#endif
	os_event_wait(finishedEvent);
}
#endif
} // namespace

InteractionDelegate::InteractionDelegate(BrowserSource *bs) : browser_source(bs)
{
	if (bs) {

		source = bs->source;
		weak_source = OBSGetWeakRef(source);
		signal_handler_connect_ref(
			obs_source_get_signal_handler(source), "rename",
			InteractionDelegate::SourceRenamed, this);

		interaction_ui =
#if defined(_WIN32)
			std::make_shared<BrowserInteractionMainWin>(
				browser_source);
#elif defined(__APPLE__)
			std::make_shared<BrowserInteractionMainMac>(
				browser_source);
#endif

	}
}

void InteractionDelegate::ShowInteraction(bool show)
{
	// WARNING:
	// In this function, we'd better not add any lock !

	if (show &&
	    (is_interaction_destroying.load() ||
	     IsInteractionShutdownInProgress())) {
		return;
	}

	if (show) {
		InteractionManager::Instance()->HideAllInteractionsExcept(this);
	}

	if (is_interaction_showing.load() != show) {
		if (show) {
			blog(LOG_INFO,
			     "Request show interaction for '%s', BrowserSource:%p",
			     obs_source_get_name(source), this);
		} else {
			blog(LOG_INFO,
			     "Request hide interaction for '%s', BrowserSource:%p",
			     obs_source_get_name(source), this);
		}
	}

	if (is_interaction_showing.load() && show) {
		is_interaction_reshow.store(true);
	} else {
		is_interaction_reshow.store(false);
	}

	is_interaction_showing.store(show);
}

bool InteractionDelegate::IsInteractionShowing() const
{
	return is_interaction_showing.load();
}

WindowHandle InteractionDelegate::GetTopHwnd() const
{
	if (interaction_ui) {
		return interaction_ui->GetInteractionMain();
	}
	return NULL;
}

void InteractionDelegate::DestroyInteraction()
{
	if (is_interaction_destroying.exchange(true)) {
		return;
	}

	is_interaction_showing.store(false);
	is_interaction_reshow.store(false);

	signal_handler_disconnect(obs_source_get_signal_handler(source),
				  "rename", InteractionDelegate::SourceRenamed,
				  this);
	InteractionManager::Instance()->OnSourceDeleted(this);

	if (interaction_display_exists.load())
		obs_queue_task(OBS_TASK_GRAPHICS, ClearInteractionDisplayTask, this, true);

	// Here we firstly post a message to make sure the window can be destroied soon.
	if (interaction_ui) {
		interaction_ui->PostDestroyInteractionUI();
	}

	blog(LOG_INFO, "To run DestroyInteraction for '%s'",
	     obs_source_get_name(source));

	ExecuteOnInteraction(
		[](INTERACTION_PTR interaction) {
			interaction->SetInteractionInfo(0, 0, nullptr);
			interaction->WaitDestroyInteractionUI();
		},
		false); // Here we must wait interaction window to be destroied, because its instance will be freed soon.
}

bool InteractionDelegate::CreateDisplay(WindowHandle hWnd, int cx, int cy)
{
	if (is_interaction_destroying.load())
		return false;
	interaction_display_exists.store(true);
	if (is_interaction_destroying.load()) {
		interaction_display_exists.store(false);
		return false;
	}

	assert(NULL == interaction_display);
	assert(NULL == reference_source);

	reference_source = obs_get_source_by_name(obs_source_get_name(source));

	if (!reference_source) {
		interaction_display_exists.store(false);
		assert(false);
		return false;
	}

	gs_init_data info = {};
	info.cx = cx;
	info.cy = cy;
	info.format = GS_BGRA;
	info.zsformat = GS_ZS_NONE;
#if defined(_WIN32)
	info.window.hwnd = hWnd;
#elif defined(__APPLE__)
	info.window.view = (id)hWnd;
#endif

	interaction_display = obs_display_create(&info, VIEW_BK_RENDER_COLOR);
	assert(interaction_display);
	if (!interaction_display) {
		obs_source_release(reference_source);
		reference_source = NULL;
		interaction_display_exists.store(false);
		return false;
	}

	display_cx = cx;
	display_cy = cy;

	obs_display_add_draw_callback(interaction_display,
				      InteractionDelegate::DrawPreview, this);

	blog(LOG_INFO,
	     "Added display for interaction for '%s', BrowserSource:%p",
	     obs_source_get_name(source), this);

	return true;
}

void InteractionDelegate::ClearDisplay()
{
	if (interaction_display) {
		obs_display_remove_draw_callback(
			interaction_display, InteractionDelegate::DrawPreview,
			this);

		obs_display_destroy(interaction_display);

		interaction_display = NULL;
		display_cx = 0;
		display_cy = 0;

		blog(LOG_INFO,
		     "Removed display for interaction for '%s', BrowserSource:%p",
		     obs_source_get_name(source), this);
	}

	if (reference_source) {
		obs_source_release(reference_source);
		reference_source = NULL;
	}
	interaction_display_exists.store(false);
}

void InteractionDelegate::OnInteractionShow(WindowHandle top_hwnd)
{
	if (is_interaction_destroying.load() ||
	    IsInteractionShutdownInProgress()) {
		return;
	}

#if defined(_WIN32)
	if (!::IsWindowVisible(top_hwnd)) {

		HWND view_hwnd = interaction_ui->GetInteractionView();
		if (view_hwnd) {
			RECT rc;
			GetClientRect(view_hwnd, &rc);

			int cx = RectWidth(rc);
			int cy = RectHeight(rc);

			if (!interaction_display) {
				CreateDisplay(view_hwnd, cx, cy);
			} else {
				if (cx != display_cx || cy != display_cy) {
					obs_display_resize(interaction_display,
							   cx, cy);
					display_cx = cx;
					display_cy = cy;
				}
			}
		}

		is_interaction_reshow.store(false);
		ExecuteOnInteraction(
			[](INTERACTION_PTR interaction) {
				interaction->ShowInteractionUI(true);
			},
			true);
	} else {
		if (is_interaction_reshow.load()) {
			is_interaction_reshow.store(false);
			ExecuteOnInteraction(
				[](INTERACTION_PTR interaction) {
					interaction->BringUIToTop();
				},
				true);
		}

		if (interaction_ui->IsResizing()) {
			if (interaction_display &&
			    obs_display_enabled(interaction_display)) {
				obs_display_set_enabled(interaction_display,
							false);
			}
			// We won't render display while resizing interaction to avoid UI flicker
			return;
		} else {
			if (interaction_display &&
			    !obs_display_enabled(interaction_display)) {
				obs_display_set_enabled(interaction_display,
							true);
			}
		}

		HWND view_hwnd = interaction_ui->GetInteractionView();

		RECT rc;
		GetClientRect(view_hwnd, &rc);

		int cx = RectWidth(rc);
		int cy = RectHeight(rc);

		if (!interaction_display) {
			CreateDisplay(view_hwnd, cx, cy);
		} else {
			if (cx != display_cx || cy != display_cy) {
				obs_display_resize(interaction_display, cx, cy);
				display_cx = cx;
				display_cy = cy;
			}
		}
	}
#elif defined(_APPLE_)
	//TODO
#endif
}

void InteractionDelegate::OnInteractionHide(WindowHandle top_hwnd)
{
#if defined(_WIN32)
	if (::IsWindowVisible(top_hwnd)) {
		ExecuteOnInteraction(
			[](INTERACTION_PTR interaction) {
				interaction->ShowInteractionUI(false);
			},
			true);
	}
#elif defined(_APPLE_)
	//TODO
#endif

	ClearDisplay();
}

void InteractionDelegate::ExecuteOnInteraction(InteractionFunc func, bool async)
{
	extern bool QueueCEFTask(std::function<void()> task);
	if (!async) {
#ifdef ENABLE_BROWSER_QT_LOOP
		if (QThread::currentThread() == qApp->thread()) {
			if (!!interaction_ui)
				func(interaction_ui);
			return;
		}
#else

		os_event_t *finishedEvent;
		os_event_init(&finishedEvent, OS_EVENT_TYPE_AUTO);

		bool success = QueueCEFTask([&]() {
			if (!!interaction_ui)
				func(interaction_ui);
			os_event_signal(finishedEvent);
		});

		if (success) {
			WaitForInteractionTask(finishedEvent);
		}
		os_event_destroy(finishedEvent);
#endif

	} else {
		INTERACTION_PTR ui = interaction_ui;
		if (!!ui) {
#ifdef ENABLE_BROWSER_QT_LOOP
            QueueBrowserTask(browser_source->cefBrowser, [=](CefRefPtr<CefBrowser> cefBrowser){
                UNUSED_PARAMETER(cefBrowser);
                if (!!ui)
                    func(ui);
            });
#else
			QueueCEFTask([=]() { func(ui); });
#endif
		}
	}
}

void InteractionDelegate::RefreshInteractionDarkMode(bool dark_mode)
{
#if defined(_WIN32)
	ExecuteOnInteraction(
		[dark_mode](INTERACTION_PTR interaction) {
			if (!interaction)
				return;

			static_cast<BrowserInteractionMainWin *>(interaction.get())
				->UpdateDarkMode(dark_mode);
		},
		true);
#else
	(void)dark_mode;
#endif
}

void InteractionDelegate::PostInteractionTitle()
{
	if (!interaction_ui || !source)
		return;

	const char *name = obs_source_get_name(source);
	if (!name || !*name || m_title.empty())
		return;

	QString title = QString::fromStdString(m_title).arg(name);
	interaction_ui->PostWindowTitle(title.toUtf8().constData());
}

void InteractionDelegate::CheckInteractionShowing()
{
	if (is_interaction_destroying.load() ||
	    IsInteractionShutdownInProgress()) {
		return;
	}

	auto top_hwnd = interaction_ui->GetInteractionMain();
#if defined(_WIN32)
	if (!::IsWindow(top_hwnd)) {
		return;
	}
#elif defined(_APPLE_)
	//TODO
#endif

	if (is_interaction_showing.load()) {
		OnInteractionShow(top_hwnd);
	} else {
		OnInteractionHide(top_hwnd);
	}
}

void InteractionDelegate::CreateInteractionUI()
{
	if (interaction_ui) {
		interaction_ui->CreateInteractionUI();
	}
}

void InteractionDelegate::SetInteractionInfo(int source_width,
					     int source_height,
					     CefRefPtr<CefBrowser> cefBrowser)
{
	if (interaction_ui) {
		interaction_ui->SetInteractionInfo(source_width, source_height,
						   cefBrowser);
	}
}

void InteractionDelegate::OpenPrismInteractionProc(void *data, calldata_t *params)
{
	auto *browserSource = static_cast<BrowserSource *>(data);
	if (!browserSource || !browserSource->interaction_delegate)
		return;

	bool open = calldata_bool(params, "open");
	if (open) {
		const HWND owner_window = reinterpret_cast<HWND>(
			calldata_ptr(params, "parent_window"));
		if (owner_window) {
			const INTERACTION_PTR interaction =
				browserSource->interaction_delegate->interaction_ui;
			extern bool QueueCEFTask(std::function<void()> task);
			QueueCEFTask([owner_window, interaction]() {
				if (!BrowserInteractionMainWin::prism_main)
					BrowserInteractionMainWin::prism_main = owner_window;

				if (!interaction ||
				    !::IsWindow(BrowserInteractionMainWin::prism_main))
					return;

				const HWND interaction_window =
					interaction->GetInteractionMain();
				if (::IsWindow(interaction_window) &&
				    ::GetWindow(interaction_window, GW_OWNER) !=
						BrowserInteractionMainWin::prism_main) {
					::SetWindowLongPtr(
						interaction_window, GWLP_HWNDPARENT,
						reinterpret_cast<LONG_PTR>(
							BrowserInteractionMainWin::prism_main));
				}
			});
		}
	}
	if (open && m_title.empty()) {
		const char *titleStr = nullptr;
		if (calldata_get_string(params, "title", &titleStr) && titleStr &&
		    *titleStr) {
			m_title = titleStr;
		}
	}
	browserSource->interaction_delegate->ShowInteraction(open);
	if (open) {
		browserSource->interaction_delegate->PostInteractionTitle();
	}
}

void InteractionDelegate::SourceRenamed(void *data, calldata_t *params)
{
	InteractionDelegate *self = (InteractionDelegate *)data;
	self->PostInteractionTitle();
}

void InteractionDelegate::DrawPreview(void *data, uint32_t cx, uint32_t cy)
{
	InteractionDelegate *interaction_delegate =
		static_cast<InteractionDelegate *>(data);

	if (!interaction_delegate->source)
		return;

	if (interaction_delegate->interaction_ui->IsResizing()) {
		return;
	}

	uint32_t sourceCX = std::max(
		obs_source_get_width(interaction_delegate->source), 1u);
	uint32_t sourceCY = std::max(
		obs_source_get_height(interaction_delegate->source), 1u);

	int x, y;
	float scale;
#if defined(_WIN32)
	GetScaleAndCenterPos(sourceCX, sourceCY, cx, cy, x, y, scale);
#elif defined(__APPLE__)
    //TODO
#endif

	int newCX = int(scale * float(sourceCX));
	int newCY = int(scale * float(sourceCY));

	gs_viewport_push();
	gs_projection_push();
	gs_ortho(0.0f, float(sourceCX), 0.0f, float(sourceCY), -100.0f, 100.0f);
	gs_set_viewport(x, y, newCX, newCY);

	obs_source_video_render(interaction_delegate->source);

	gs_projection_pop();
	gs_viewport_pop();
}

void InteractionDelegate::OnModuleLoad()
{
	InteractionManager::Instance()->OnModuleLoad();
	InteractionViewWin::RegisterClassName();
	BrowserInteractionMainWin::RegisterClassName();
}

void InteractionDelegate::OnModuleUnload()
{
	InteractionManager::Instance()->OnModuleUnload();
	BrowserInteractionMainWin::UnregisterClassName();
	InteractionViewWin::UnregisterClassName();
}
