/**
 * Copyright Off World Live Ltd (https://offworld.live), 2019-2021
 *
 * and licenced under the GPL v2 (https://www.gnu.org/licenses/old-licenses/gpl-2.0.en.html)
 *
 * Many thanks to authors of https://github.com/baffler/OBS-OpenVR-Input-Plugin which
 * was used as guidance to working with the OBS Studio APIs
 */

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <sys/stat.h>
#include <QAction>
#include <QMainWindow>
#include <QPointer>
#include <libutils-api.h>

#include "win-spout.h"
#include "ui/win-spout-output-settings.h"
#include "win-spout-config.h"

OBS_DECLARE_MODULE()
OBS_MODULE_AUTHOR("Off World Live")
OBS_MODULE_USE_DEFAULT_LOCALE("win-spout2", "en-US")

extern struct obs_source_info create_spout_source_info();
struct obs_source_info spout_source_info;

extern struct obs_output_info create_spout_output_info();
struct obs_output_info spout_output_info;

extern struct obs_source_info create_spout_filter_info();
struct obs_source_info spout_filter_info;

// QPointer: nulls itself when the main-window parent destroys the dialog,
// so the unload cleanup below cannot double-delete it
QPointer<win_spout_output_settings> spout_output_settings;
obs_output_t *win_spout_out;
static bool s_shuttingDown = false;

static void spout_obs_event(enum obs_frontend_event event, void *)
{
	if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING) {
		// Let all FINISHED_LOADING handlers initialize their canvases before Spout
		// starts consuming the completed main canvas.
		pls_async_call_mt(spout_output_settings, [](win_spout_output_settings *settings) {
			if (!s_shuttingDown)
				settings->startAutomatically();
		});
	} else if (event == OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN) {
		s_shuttingDown = true;
	}
	if (event == OBS_FRONTEND_EVENT_EXIT) {
		s_shuttingDown = true;
		// Persist settings on shutdown (replaces former PLS_FRONTEND_EVENT_PRISM_SHUTTING_DOWN handling)
		if (spout_output_settings)
			spout_output_settings->save_settings();

		if (!win_spout_out) {
			return;
		}

		obs_output_stop(win_spout_out);
		obs_output_release(win_spout_out);
		win_spout_out = nullptr;
	}
}

bool obs_module_load(void)
{
	// PRISM ships this built-in Spout plugin as "win-spout2". If the user has also
	// installed the official OBS "win-spout" plugin in a shared OBS plugin directory, libobs would
	// load it as a second module and it would add a duplicate "Spout Output Settings" tools menu
	// (its source/output/filter registrations are rejected as duplicates, but its menu is not).
	// Our plugin directory is searched before the shared OBS directory, so this module loads first;
	// disabling "win-spout" here - before libobs enumerates it - makes libobs skip that copy
	// entirely (no dlopen, no duplicate registration, no duplicate menu).
	//
	// Keep this call BEFORE the D3D11 check below: the official win-spout is also D3D11 shared-texture
	// based, so on a non-D3D11 (e.g. OpenGL) renderer it would hit the same filter crash this plugin
	// guards against. Disabling it unconditionally suppresses the duplicate menu
	// on D3D11 and prevents the external copy from crashing on non-D3D11. Do not move it past the
	// early return.
	obs_add_disabled_module("win-spout");

	// fix a crash where prism uses opengl as renderer
	obs_enter_graphics();
	bool graphics_uses_d3d11 = gs_get_device_type() == GS_DEVICE_DIRECT3D_11;
	obs_leave_graphics();

	// Spout is D3D11 shared-texture based: the source opens senders via
	// gs_texture_open_shared and the filter/output use SpoutDX. Register
	// nothing when the renderer is not D3D11 instead of offering sources
	// that cannot work.
	if (!graphics_uses_d3d11) {
		PLS_WARN(SPOUT_LOG_MODULE, "win-spout: not registered because the renderer is not D3D11.");
		return true;
	}

	// load spout - source
	spout_source_info = create_spout_source_info();
	obs_register_source(&spout_source_info);

	// load spout output
	QMainWindow *main_window = (QMainWindow *)obs_frontend_get_main_window();

	if (!main_window) {
		PLS_ERROR(SPOUT_LOG_MODULE, "Can't get main window!");
		return false;
	}

	win_spout_config *config = win_spout_config::get();
	config->load();

	spout_output_info = create_spout_output_info();
	obs_register_output(&spout_output_info);

	QAction *menu_action = (QAction *)obs_frontend_add_tools_menu_qaction(obs_module_text("toolslabel"));

	obs_frontend_push_ui_translation(obs_module_get_string);
	spout_output_settings = new win_spout_output_settings(main_window);
	obs_frontend_pop_ui_translation();

	auto menu_cb = [] {
		if (spout_output_settings)
			spout_output_settings->toggle_show_hide();
	};
	menu_action->connect(menu_action, &QAction::triggered, menu_cb);

	obs_frontend_add_event_callback(spout_obs_event, nullptr);

	// load spout filter (D3D11 renderer guaranteed by the check above)
	spout_filter_info = create_spout_filter_info();
	obs_register_source(&spout_filter_info);

	PLS_INFO(SPOUT_LOG_MODULE, "win-spout loaded!");

	return true;
}

void obs_module_unload()
{
	s_shuttingDown = true;
	obs_frontend_remove_event_callback(spout_obs_event, nullptr);

	// Idempotent cleanup for unload paths that never saw the EXIT event.
	// On normal shutdown the EXIT handler has already released the output
	// and nulled the pointer; releasing here is still safe because
	// obs_module_unload runs before obs_free_data in obs_shutdown.
	if (win_spout_out) {
		obs_output_stop(win_spout_out);
		obs_output_release(win_spout_out);
		win_spout_out = nullptr;
	}

	// QPointer is already null when the main-window parent deleted the
	// dialog, so this cannot double-delete.
	if (spout_output_settings) {
		spout_output_settings->save_settings();
		delete spout_output_settings;
	}

	PLS_INFO(SPOUT_LOG_MODULE, "win-spout unloaded!");
}

const char *obs_module_name()
{
	return "win-spout";
}

const char *obs_module_description()
{
	return "Spout input/output for PRISM Studio";
}

bool spout_output_start(const char *SpoutName)
{
	if (!win_spout_out) {
		obs_data_t *settings = obs_data_create();
		obs_data_set_string(settings, SPOUT_OUTPUT_SENDER_NAME, SpoutName);
		win_spout_out = obs_output_create("spout_output", "PRISM Spout Output", settings, NULL);
		obs_data_release(settings);

		if (!win_spout_out) {
			PLS_ERROR(SPOUT_LOG_MODULE, "Failed to create spout output!");
			return false;
		}
	}

	obs_data_t *settings = obs_output_get_settings(win_spout_out);
	obs_data_set_string(settings, SPOUT_OUTPUT_SENDER_NAME, SpoutName);
	obs_output_update(win_spout_out, settings);
	obs_data_release(settings);
	// The Spout output consumes the completed GPU canvas, not raw video/audio.
	return obs_output_start(win_spout_out);
}

void spout_output_stop()
{
	if (win_spout_out) {
		obs_output_stop(win_spout_out);
	}
}
