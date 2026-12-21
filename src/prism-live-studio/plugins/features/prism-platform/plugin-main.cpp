/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include <obs-frontend-api.h>
#include <obs-module.h>

#include <memory>

#include <QMainWindow>

#include <EventBus.h>
#include <InstanceManager.h>
#include <ISideBar.h>
#include <liblog.h>
#include <libprism.h>
#include <obs.hpp>

#include "ChannelDashboard.h"
#include "ChannelDashboardSideBarButton.h"

PLS_DECLARE_MODULE()
OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("prism-platform", "en-US")
MODULE_EXPORT const char *obs_module_description(void)
{
	return "PRISM Streaming control dock";
}

namespace {
std::shared_ptr<ChannelDashboard> g_dashboardInstance;
std::shared_ptr<ChannelDashboardSideBarButton> g_sideBarButton;
constexpr auto kPrismDocksResetSignal = "prism_docks_reset";

void onPrismDocksReset(void *, calldata_t *)
{
	emit pls_event_bus() -> prismDocksReset();
}

void hideDashboardSideBar()
{
	const auto sideBar = pls_query_instance<pls::ISideBar>(pls::IID::SideBar);
	if (!sideBar)
		return;
	auto *widget = sideBar->widget(pls::SideBarButtonIndex::ChannelDashboard);
	if (!widget)
		return;
	widget->setVisible(false);
	widget->setEnabled(false);
	sideBar->setChecked(pls::SideBarButtonIndex::ChannelDashboard, false);
}

void unregisterDashboardInstance()
{
	if (!g_dashboardInstance)
		return;
	pls_instance_manager()->unregisterInstance(pls::IID::ChannelDashboard, g_dashboardInstance);
	g_dashboardInstance.reset();
}

void dashboardLifecycleFrontendEventCallback(enum obs_frontend_event event, void *)
{
	if (event != OBS_FRONTEND_EVENT_EXIT)
		return;
	unregisterDashboardInstance();
	obs_frontend_remove_event_callback(dashboardLifecycleFrontendEventCallback, nullptr);
}

} // namespace

const char *obs_module_name()
{
	return "prism-platform";
}

bool obs_module_load(void)
{
	pls_init_css();
	g_dashboardInstance = std::make_shared<ChannelDashboard>();
	g_sideBarButton = std::make_shared<ChannelDashboardSideBarButton>();
	pls_register_instance(g_dashboardInstance);
	pls_register_instance(g_sideBarButton);
	hideDashboardSideBar();
	return true;
}

void obs_module_post_load(void)
{
	auto *mainWindow = qobject_cast<QMainWindow *>(static_cast<QWidget *>(obs_frontend_get_main_window()));
	if (!mainWindow) {
		PLS_ERROR("prism-platform", "OBS main window is unavailable");
		return;
	}

	if (!g_dashboardInstance) {
		PLS_ERROR("prism-platform", "ChannelDashboard instance is unavailable");
		return;
	}
	hideDashboardSideBar();
	// OBS dispatches frontend callbacks in reverse registration order. Register cleanup first so it only removes callbacks that have already run.
	obs_frontend_add_event_callback(dashboardLifecycleFrontendEventCallback, nullptr);
	g_dashboardInstance->frontendReady(mainWindow);
	signal_handler_add(obs_get_signal_handler(), "void prism_docks_reset()");
	signal_handler_connect(obs_get_signal_handler(), kPrismDocksResetSignal, onPrismDocksReset, nullptr);
}

void obs_module_unload(void)
{
	signal_handler_disconnect(obs_get_signal_handler(), kPrismDocksResetSignal, onPrismDocksReset, nullptr);
	obs_frontend_remove_event_callback(dashboardLifecycleFrontendEventCallback, nullptr);
	if (g_sideBarButton)
		pls_unregister_instance(g_sideBarButton);
	unregisterDashboardInstance();
	g_sideBarButton.reset();
	// App-only unload: OBS main-window ownership destroys the Dock and content.
}
