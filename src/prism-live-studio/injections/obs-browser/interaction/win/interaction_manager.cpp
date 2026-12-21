/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "interaction_manager.h"
#include "obs-browser-source.hpp"
#include <obs-frontend-api.h>
#include <qapplication.h>
#include <qstylehints.h>
#include <qthread.h>
#include <atomic>
#include <vector>

static std::atomic_bool interaction_shutdown_in_progress = false;

void BeginInteractionShutdown()
{
	interaction_shutdown_in_progress.store(true);
}

bool IsInteractionShutdownInProgress()
{
	return interaction_shutdown_in_progress.load();
}

static void handle_interaction_frontend_event(enum obs_frontend_event event,
					      void *)
{
	if (event == OBS_FRONTEND_EVENT_THEME_CHANGED) {
		InteractionManager::Instance()->UpdateEffectiveDarkMode(
			qApp->styleHints()->colorScheme());
		return;
	}

	if (event == OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING) {
		InteractionManager::Instance()->ShutdownAllInteractions();
		return;
	}

	if (event != OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN)
		return;

	BeginInteractionShutdown();
	InteractionManager::Instance()->ShutdownAllInteractions();
}

//------------------------------------------------------------------------
InteractionManager *InteractionManager::Instance()
{
	static InteractionManager instance;
	return &instance;
}

InteractionManager::InteractionManager()
{
	qRegisterMetaType<SOURCE_HANDLE>("SOURCE_HANDLE");
}

InteractionManager::~InteractionManager() {}

void InteractionManager::OnModuleLoad()
{
	Q_ASSERT(QThread::currentThread() == qApp->thread());

	UpdateEffectiveDarkMode(qApp->styleHints()->colorScheme());
	system_color_scheme_connection = QObject::connect(
		qApp->styleHints(), &QStyleHints::colorSchemeChanged, qApp,
		[](Qt::ColorScheme color_scheme) {
			InteractionManager::Instance()->UpdateEffectiveDarkMode(
				color_scheme);
		});

	obs_frontend_add_event_callback(handle_interaction_frontend_event,
					 nullptr);
}

void InteractionManager::OnModuleUnload()
{
	obs_frontend_remove_event_callback(handle_interaction_frontend_event,
					   nullptr);
	QObject::disconnect(system_color_scheme_connection);
	system_color_scheme_connection = {};
}

bool InteractionManager::EffectiveDarkMode() const
{
	return effective_dark_mode.load();
}

void InteractionManager::UpdateEffectiveDarkMode(
	Qt::ColorScheme system_color_scheme)
{
	const bool dark_mode = obs_frontend_is_theme_dark() &&
			       system_color_scheme == Qt::ColorScheme::Dark;
	if (effective_dark_mode.exchange(dark_mode) == dark_mode)
		return;

	RefreshInteractionDarkMode(dark_mode);
}

void InteractionManager::RefreshInteractionDarkMode(bool dark_mode)
{
	std::vector<std::shared_ptr<InteractionDelegate>> delegates;
	{
		std::lock_guard<std::mutex> lock(source_lock);
		for (const auto &pair : source_list) {
			if (auto delegate = pair.second.lock())
				delegates.push_back(delegate);
		}
	}

	for (const auto &delegate : delegates) {
		OBSSource source = OBSGetStrongRef(delegate->weak_source);
		if (source)
			delegate->RefreshInteractionDarkMode(dark_mode);
	}
}

void InteractionManager::OnSourceCreated(const std::shared_ptr<InteractionDelegate> &src)
{
	std::lock_guard<std::mutex> lock(source_lock);
	source_list[src->browser_source] = src;
}

void InteractionManager::OnSourceDeleted(InteractionDelegate *src)
{
	std::lock_guard<std::mutex> lock(source_lock);
	auto found = source_list.find(src->browser_source);
	if (found != source_list.end() && found->second.lock().get() == src)
		source_list.erase(found);
}

void InteractionManager::RequestHideInteraction(SOURCE_HANDLE hdl)
{
	QMetaObject::invokeMethod(this, "OnHideInteractionSlot",
				  Q_ARG(SOURCE_HANDLE, hdl));
}

void InteractionManager::OnHideInteractionSlot(SOURCE_HANDLE hdl)
{
	std::shared_ptr<InteractionDelegate> interaction_delegate;
	{
		std::lock_guard<std::mutex> lock(source_lock);
		auto found = source_list.find(hdl);
		if (found == source_list.end())
			return;
		interaction_delegate = found->second.lock();
	}

	if (!interaction_delegate)
		return;

	OBSSource source_ref = OBSGetStrongRef(interaction_delegate->weak_source);
	if (!source_ref)
		return;

	std::string source_name;
	const char *name = obs_source_get_name(source_ref);
	if (name)
		source_name = name;

	if (!source_name.empty()) {
		obs_source_t *source = obs_get_source_by_name(source_name.c_str());
		if (source) {
			calldata_t params = {};
			calldata_set_bool(&params, "open", false);
			const bool handled = proc_handler_call(obs_source_get_proc_handler(source),
						       "open_prism_interaction", &params);
			calldata_free(&params);
			obs_source_release(source);
			if (handled)
				return;
		}
	}

	blog(LOG_WARNING, "[obs-browser]: Falling back to direct interaction hide, BrowserSource:%p", hdl);
	interaction_delegate->ShowInteraction(false);
}

void InteractionManager::HideAllInteractionsExcept(InteractionDelegate *current)
{
	std::vector<std::pair<std::shared_ptr<InteractionDelegate>, WindowHandle>> targets;
	{
		std::lock_guard<std::mutex> lock(source_lock);
		for (const auto &pair : source_list) {
			if (auto delegate = pair.second.lock()) {
				if (delegate.get() != current && delegate->IsInteractionShowing())
					targets.push_back({delegate, delegate->GetTopHwnd()});
			}
		}
	}

	for (const auto &target : targets) {
		if (target.first) {
			OBSSource source = OBSGetStrongRef(target.first->weak_source);
			if (source)
				target.first->ShowInteraction(false);
		}
	}
}

void InteractionManager::ShutdownAllInteractions()
{
	std::vector<std::shared_ptr<InteractionDelegate>> delegates;
	{
		std::lock_guard<std::mutex> lock(source_lock);
		for (const auto &pair : source_list) {
			if (auto delegate = pair.second.lock())
				delegates.push_back(delegate);
		}
	}

	for (const auto &delegate : delegates) {
		OBSSource source = OBSGetStrongRef(delegate->weak_source);
		if (source)
			delegate->DestroyInteraction();
	}
}
