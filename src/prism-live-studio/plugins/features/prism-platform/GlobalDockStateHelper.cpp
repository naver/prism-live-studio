/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "GlobalDockStateHelper.h"

#include <QByteArray>
#include <QMainWindow>
#include <QWidget>

#include <liblog.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>

namespace {
QMainWindow *mainWindow()
{
	return qobject_cast<QMainWindow *>(static_cast<QWidget *>(obs_frontend_get_main_window()));
}
} // namespace

void GlobalDockStateHelper::markAppStartupFinished()
{
	m_isAppStartup = false;
	PLS_INFO("GlobalDockStateHelper", "[markAppStartupFinished] app startup finished");
}

bool GlobalDockStateHelper::isAppStartup() const
{
	return m_isAppStartup;
}

bool GlobalDockStateHelper::beginInitialization()
{
	m_currentInitFromAppStartup = m_isAppStartup;
	return m_currentInitFromAppStartup;
}

bool GlobalDockStateHelper::isCurrentInitializationFromAppStartup() const
{
	return m_currentInitFromAppStartup;
}

void GlobalDockStateHelper::finishInitialization()
{
	m_currentInitFromAppStartup = false;
}

void GlobalDockStateHelper::restoreState()
{
	auto *window = mainWindow();
	if (!window)
		return;

	if (config_t *config = obs_frontend_get_user_config()) {
		const char *dockState = config_get_string(config, "BasicWindow", "DockState");
		if (dockState && *dockState) {
			const bool restored = window->restoreState(QByteArray::fromBase64(QByteArray(dockState)));
			PLS_INFO("GlobalDockStateHelper", "[restoreState] restored=%s", pls_bool_2_string(restored));
		}
	}
}

void GlobalDockStateHelper::saveState()
{
	auto *window = mainWindow();
	if (!window)
		return;

	if (config_t *config = obs_frontend_get_user_config()) {
		config_set_string(config, "BasicWindow", "DockState", window->saveState().toBase64().constData());
		config_save_safe(config, "tmp", nullptr);
		PLS_INFO("GlobalDockStateHelper", "[saveState] saved");
	}
}
