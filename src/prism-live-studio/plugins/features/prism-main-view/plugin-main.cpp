/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>
#include <liblog.h>
#include <libprism.h>
#include <libutils-api.h>

#include <qmainwindow.h>
#include <qtoolbar.h>

#include "InstanceManager.h"
#include "PLSSideBar.h"
#include "PLSWinGlobalOverlayController.h"

#include <memory>
#include <qtimer.h>

PLS_DECLARE_MODULE()
OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("prism-main-view", "en-US")
MODULE_EXPORT const char *obs_module_description(void)
{
	return "PRISM main view";
}

static std::shared_ptr<SideBarImpl> s_sideBarImpl;

static void showOnboardingIfNeeded()
{
	if (PLSWinGlobalOverlayController::isOnboardingCompleted())
		return;

	auto *mainWindow = qobject_cast<QMainWindow *>(static_cast<QWidget *>(obs_frontend_get_main_window()));
	if (!mainWindow)
		return;

	auto *controller = new PLSWinGlobalOverlayController(mainWindow);
	controller->showIfNeeded();
}

static void frontend_event_callback(enum obs_frontend_event event, void *private_data)
{
	if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING) {
		PLSSideBar::instance()->raise();
		if (!PLSWinGlobalOverlayController::isOnboardingCompleted()) {
			pls_async_call_mt([]() {
				pls_check_app_exiting();
				QTimer::singleShot(1000, [] {
					pls_check_app_exiting();
					showOnboardingIfNeeded();
				});
			});
		}
	}
}

const char *obs_module_name()
{
	return "prism-main-view";
}

bool obs_module_load(void)
{
	pls_init_css();

	auto mainWindow = (QMainWindow *)obs_frontend_get_main_window();
	if (config_t *userConfig = obs_frontend_get_user_config(); !userConfig || !config_has_user_value(userConfig, "BasicWindow", "geometry")) {
		mainWindow->resize(1300, mainWindow->height());
	}
	auto sideBarToolBar = new QToolBar("SideBarToolBar");
	sideBarToolBar->setObjectName("sideBarToolBar");
	sideBarToolBar->setFixedWidth(PLS_SIDEBAR_WIDTH);
	sideBarToolBar->setFloatable(false);
	sideBarToolBar->setMovable(false);
	mainWindow->addToolBar(Qt::RightToolBarArea, sideBarToolBar);
	auto sideBarPlaceholder = new QWidget(sideBarToolBar);
	sideBarPlaceholder->setFixedWidth(PLS_SIDEBAR_WIDTH);
	sideBarPlaceholder->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
	sideBarToolBar->addWidget(sideBarPlaceholder);

	auto sideBar = new PLSSideBar(mainWindow);
	sideBar->setObjectName("sideBar");
	sideBar->init(mainWindow, sideBarToolBar);

	s_sideBarImpl = std::make_shared<SideBarImpl>(sideBar);
	pls_register_instance(s_sideBarImpl);
	obs_frontend_add_event_callback(frontend_event_callback, nullptr);

	return true;
}

void obs_module_post_load(void)
{
	pls_start_resource_download();
	auto sideBar = PLSSideBar::instance();
	sideBar->loadButtons();
	sideBar->raise();
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(frontend_event_callback, nullptr);
	if (auto *mainWindow = qobject_cast<QMainWindow *>(static_cast<QWidget *>(obs_frontend_get_main_window()))) {
		auto *object = mainWindow->findChild<QObject *>(QStringLiteral("PLSWinGlobalOverlayController"), Qt::FindDirectChildrenOnly);
		delete static_cast<PLSWinGlobalOverlayController *>(object);
	}
	pls_unregister_instance(s_sideBarImpl);
	s_sideBarImpl.reset();
}
