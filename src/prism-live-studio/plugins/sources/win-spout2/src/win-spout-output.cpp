/**
 * Copyright Off World Live Ltd (https://offworld.live), 2019-2021
 *
 * and licenced under the GPL v2 (https://www.gnu.org/licenses/old-licenses/gpl-2.0.en.html)
 *
 * Many thanks to authors of https://github.com/baffler/OBS-OpenVR-Input-Plugin which
 * was used as guidance to working with the OBS Studio APIs
 */

#include <obs-module.h>
#include <graphics/vec2.h>
#include <util/threading.h>
#include "win-spout.h"

#include "SpoutDX.h"

struct spout_output {
	spoutDX *sender;
	obs_output_t *output;
	// owned copy: obs_data_get_string pointers belong to the settings
	// object and may be freed/replaced outside our control
	char senderName[256];
	// Only settings cross threads; all sender/texture access holds the OBS graphics context.
	pthread_mutex_t mutex;
	char active_sender_name[256];
	gs_texrender_t *texrender;
	gs_texture_t *send_texture[2];
	uint32_t width;
	uint32_t height;
	uint64_t last_frame_time;
	unsigned int current_texture;
	bool previous_ready;
	bool send_failed;
	bool device_ready;
	bool loss_callbacks_registered;
};

// Forward decls
static void win_spout_output_destroy(void *data);
static void win_spout_output_render(void *data);

static void spout_device_release(void *data)
{
	spout_output *context = (spout_output *)data;
	context->sender->ReleaseSender();
	context->sender->CloseDirectX11();
	context->device_ready = false;
	context->previous_ready = false;
}

static void spout_device_rebuild(void *device, void *data)
{
	spout_output *context = (spout_output *)data;
	context->device_ready = device && context->sender->OpenDirectX11((ID3D11Device *)device);
	// ReleaseSender clears the SDK's name. Restore it after a device rebuild so
	// existing receivers can reconnect to the same output.
	if (context->device_ready)
		context->device_ready = context->sender->SetSenderName(context->active_sender_name);
	if (!context->device_ready)
		PLS_ERROR(SPOUT_LOG_MODULE, "Failed to open the OBS DX11 device for Spout output");
}

// Called with the graphics context held, after unregistering the render callback.
static void release_spout_graphics(spout_output *context)
{
	if (context->loss_callbacks_registered) {
		gs_unregister_loss_callbacks(context);
		context->loss_callbacks_registered = false;
	}
	spout_device_release(context);
	gs_texrender_destroy(context->texrender);
	context->texrender = nullptr;
	for (auto &texture : context->send_texture) {
		gs_texture_destroy(texture);
		texture = nullptr;
	}
	context->width = context->height = 0;
}

static const char *win_spout_output_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("outputname");
}

static void win_spout_output_update(void *data, obs_data_t *settings)
{
	spout_output *context = (spout_output *)data;
	pthread_mutex_lock(&context->mutex);
	memset(context->senderName, 0, sizeof(context->senderName));
	strncpy(context->senderName, obs_data_get_string(settings, SPOUT_OUTPUT_SENDER_NAME), sizeof(context->senderName) - 1);
	pthread_mutex_unlock(&context->mutex);
}

static void *win_spout_output_create(obs_data_t *settings, obs_output_t *output)
{
	spout_output *context = (spout_output *)bzalloc(sizeof(spout_output));
	context->output = output;
	context->sender = new spoutDX;

	pthread_mutex_init_value(&context->mutex);
	if (pthread_mutex_init(&context->mutex, NULL) != 0) {
		PLS_ERROR(SPOUT_LOG_MODULE, "Failed to create mutex for spout output!");
		delete context->sender;
		bfree(context);
		return nullptr;
	}

	win_spout_output_update(context, settings);

	return context;
}

static void win_spout_output_destroy(void *data)
{
	spout_output *context = (spout_output *)data;

	if (!context) {
		return;
	}

	obs_remove_main_rendered_callback(win_spout_output_render, context);
	obs_enter_graphics();
	release_spout_graphics(context);
	delete context->sender;
	obs_leave_graphics();

	pthread_mutex_destroy(&context->mutex);
	bfree(context);
}

bool win_spout_output_start(void *data)
{
	spout_output *context = (spout_output *)data;

	obs_video_info ovi{};
	if (!obs_get_video_info(&ovi) || !ovi.output_width || !ovi.output_height) {
		PLS_ERROR(SPOUT_LOG_MODULE, "Trying to start Spout output with no video!");
		return false;
	}

	calldata_t cd;
	calldata_init(&cd);
	proc_handler_t *procs = obs_get_proc_handler();
	const bool called = procs && proc_handler_call(procs, "prism_dual_output_should_block_output_start", &cd);
	const bool blocked = called && calldata_bool(&cd, "blocked");
	calldata_free(&cd);
	if (blocked) {
		PLS_INFO(SPOUT_LOG_MODULE, "Blocked Spout output start while a Dual Output scene collection dialog is active");
		return false;
	}
	obs_output_t *output = context->output;
	if (!obs_output_can_begin_data_capture(output, 0)) {
		PLS_ERROR(SPOUT_LOG_MODULE, "Unable to begin data capture!");
		return false;
	}

	char senderName[sizeof(context->senderName)];
	pthread_mutex_lock(&context->mutex);
	memcpy(senderName, context->senderName, sizeof(senderName));
	pthread_mutex_unlock(&context->mutex);

	obs_enter_graphics();
	context->sender->SetMaxSenders(255);
	memcpy(context->active_sender_name, senderName, sizeof(senderName));
	spout_device_rebuild(gs_get_device_obj(), context);
	bool ready = context->device_ready;
	if (ready) {
		context->texrender = gs_texrender_create(GS_BGRA, GS_ZS_NONE);
		context->current_texture = 0;
		context->last_frame_time = 0;
		context->send_failed = false;
		gs_device_loss callbacks = {spout_device_release, spout_device_rebuild, context};
		gs_register_loss_callbacks(&callbacks);
		context->loss_callbacks_registered = true;
	} else {
		release_spout_graphics(context);
	}
	obs_leave_graphics();
	if (!ready)
		return false;

	// flags=0 keeps OBS start/stop signalling without subscribing to CPU frames.
	if (!obs_output_begin_data_capture(output, 0)) {
		obs_enter_graphics();
		release_spout_graphics(context);
		obs_leave_graphics();
		PLS_ERROR(SPOUT_LOG_MODULE, "Unable to start capture!");
		return false;
	}

	obs_add_main_rendered_callback(win_spout_output_render, context);
	PLS_INFO(SPOUT_LOG_MODULE, "Creating GPU capture with name: %s, width: %u, height: %u", senderName, ovi.output_width, ovi.output_height);
	return true;
}

void win_spout_output_stop(void *data, uint64_t ts)
{
	UNUSED_PARAMETER(ts);

	spout_output *context = (spout_output *)data;

	// Removal waits for an in-flight draw. Do not hold graphics/settings locks here.
	obs_remove_main_rendered_callback(win_spout_output_render, context);
	obs_enter_graphics();
	release_spout_graphics(context);
	obs_leave_graphics();
	obs_output_end_data_capture(context->output);
}

static gs_effect_t *spout_scale_effect(const obs_video_info &ovi)
{
	// Match the main output's downscale selection, including its small/large-scale fallbacks.
	obs_base_effect type = OBS_EFFECT_BICUBIC;
	if (abs((int)ovi.base_width - (int)ovi.output_width) <= 16 && abs((int)ovi.base_height - (int)ovi.output_height) <= 16) {
		type = OBS_EFFECT_DEFAULT;
	} else if (ovi.output_width < ovi.base_width / 2 && ovi.output_height < ovi.base_height / 2) {
		type = OBS_EFFECT_BILINEAR_LOWRES;
	} else {
		switch (ovi.scale_type) {
		case OBS_SCALE_BILINEAR:
			type = OBS_EFFECT_DEFAULT;
			break;
		case OBS_SCALE_LANCZOS:
			type = OBS_EFFECT_LANCZOS;
			break;
		case OBS_SCALE_AREA:
			type = OBS_EFFECT_AREA;
			break;
		default:
			break;
		}
	}
	gs_effect_t *effect = obs_get_base_effect(type);
	if (!effect)
		effect = obs_get_base_effect(OBS_EFFECT_BICUBIC);
	return effect ? effect : obs_get_base_effect(OBS_EFFECT_DEFAULT);
}

static bool spout_has_alpha(video_format format)
{
	switch (format) {
	case VIDEO_FORMAT_RGBA:
	case VIDEO_FORMAT_BGRA:
	case VIDEO_FORMAT_I40A:
	case VIDEO_FORMAT_I42A:
	case VIDEO_FORMAT_YUVA:
	case VIDEO_FORMAT_AYUV:
	case VIDEO_FORMAT_YA2L:
		return true;
	default:
		return false;
	}
}

static bool render_spout_frame(spout_output *context, gs_texture_t *main_texture, const obs_video_info &ovi)
{
	const gs_color_space source_space = gs_get_color_space();
	gs_effect_t *effect = spout_scale_effect(ovi);
	gs_texrender_reset(context->texrender);
	if (!effect || !gs_texrender_begin(context->texrender, ovi.output_width, ovi.output_height))
		return false;

	vec4 clear_color;
	vec4_set(&clear_color, 0.0f, 0.0f, 0.0f, 1.0f);
	gs_clear(GS_CLEAR_COLOR, &clear_color, 0.0f, 0);
	gs_ortho(0.0f, (float)ovi.output_width, 0.0f, (float)ovi.output_height, -100.0f, 100.0f);
	gs_blend_state_push();
	// YUV/BGRX raw output was opaque; retain alpha only for formats that carried it.
	const bool alpha = spout_has_alpha(ovi.output_format);
	gs_blend_function_separate(GS_BLEND_ONE, GS_BLEND_ZERO, alpha ? GS_BLEND_ONE : GS_BLEND_ZERO, alpha ? GS_BLEND_ZERO : GS_BLEND_ONE);
	gs_enable_blending(true);
	const bool previous_srgb = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(true);
	gs_effect_set_texture_srgb(gs_effect_get_param_by_name(effect, "image"), main_texture);
	vec2 base;
	vec2_set(&base, (float)ovi.base_width, (float)ovi.base_height);
	if (gs_eparam_t *param = gs_effect_get_param_by_name(effect, "base_dimension"))
		gs_effect_set_vec2(param, &base);
	vec2_set(&base, 1.0f / ovi.base_width, 1.0f / ovi.base_height);
	if (gs_eparam_t *param = gs_effect_get_param_by_name(effect, "base_dimension_i"))
		gs_effect_set_vec2(param, &base);
	const char *technique = "Draw";
	if (source_space == GS_CS_709_EXTENDED) {
		technique = "DrawTonemap";
	} else if (source_space == GS_CS_709_SCRGB) {
		gs_effect_set_float(gs_effect_get_param_by_name(effect, "multiplier"), 80.0f / obs_get_video_sdr_white_level());
		technique = "DrawMultiplyTonemap";
	}
	while (gs_effect_loop(effect, technique))
		gs_draw_sprite(main_texture, 0, ovi.output_width, ovi.output_height);
	gs_enable_framebuffer_srgb(previous_srgb);
	gs_blend_state_pop();
	gs_texrender_end(context->texrender);
	return true;
}

static bool send_spout_frame(spout_output *context, gs_texture_t *main_texture, const obs_video_info &ovi)
{
	if (context->width != ovi.output_width || context->height != ovi.output_height) {
		gs_texture_t *textures[2] = {};
		for (auto &texture : textures)
			texture = gs_texture_create(ovi.output_width, ovi.output_height, GS_BGRA_UNORM, 1, nullptr, 0);
		if (!textures[0] || !textures[1]) {
			gs_texture_destroy(textures[0]);
			gs_texture_destroy(textures[1]);
			return false;
		}
		for (size_t i = 0; i < 2; ++i) {
			gs_texture_destroy(context->send_texture[i]);
			context->send_texture[i] = textures[i];
		}
		context->width = ovi.output_width;
		context->height = ovi.output_height;
		context->previous_ready = false;
	}
	if (!render_spout_frame(context, main_texture, ovi))
		return false;

	// GS_BGRA has an sRGB render view but a typeless D3D resource. Spout requires
	// typed BGRA_UNORM; copying compatible resources preserves the encoded pixels.
	gs_copy_texture(context->send_texture[context->current_texture], gs_texrender_get_texture(context->texrender));
	bool ok = true;
	if (context->previous_ready) {
		auto *texture = (ID3D11Texture2D *)gs_texture_get_obj(context->send_texture[1 - context->current_texture]);
		ok = context->sender->SendTexture(texture);
	}
	// As in the Spout filter, send the previous frame to avoid a per-frame flush.
	context->current_texture = 1 - context->current_texture;
	context->previous_ready = true;
	return ok;
}

static void win_spout_output_render(void *data)
{
	spout_output *context = (spout_output *)data;
	obs_video_info ovi{};
	if (!context->device_ready || !obs_get_video_info(&ovi))
		return;
	gs_texture_t *main_texture = obs_get_main_texture();
	// Rendered callbacks run for every mix. Only consume the completed main canvas,
	// never the portrait canvas or an encoder's auxiliary mix.
	if (!main_texture || gs_get_render_target() != main_texture)
		return;
	const uint64_t frame_time = obs_get_video_frame_time();
	if (context->last_frame_time == frame_time)
		return;
	context->last_frame_time = frame_time;

	const bool ok = send_spout_frame(context, main_texture, ovi);
	if (!ok && !context->send_failed)
		PLS_ERROR(SPOUT_LOG_MODULE, "Failed to render or send the Spout output texture");
	else if (ok && context->send_failed)
		PLS_INFO(SPOUT_LOG_MODULE, "Spout GPU output recovered");
	context->send_failed = !ok;
}

obs_properties_t *win_spout_output_getproperties(void *data)
{
	UNUSED_PARAMETER(data);

	obs_properties_t *props = obs_properties_create();
	obs_properties_set_flags(props, OBS_PROPERTIES_DEFER_UPDATE);

	obs_properties_add_text(props, SPOUT_OUTPUT_SENDER_NAME, obs_module_text("outputname"), OBS_TEXT_DEFAULT);

	return props;
}

struct obs_output_info create_spout_output_info()
{
	struct obs_output_info spout_output_info = {};

	spout_output_info.id = "spout_output";
	// Frames are supplied by our GPU callback. OBS_OUTPUT_VIDEO would subscribe
	// to raw CPU frames and keep staging/readback active even without raw_video work.
	spout_output_info.flags = 0;
	spout_output_info.get_name = win_spout_output_get_name;
	spout_output_info.create = win_spout_output_create;
	spout_output_info.destroy = win_spout_output_destroy;
	spout_output_info.start = win_spout_output_start;
	spout_output_info.update = win_spout_output_update;
	spout_output_info.stop = win_spout_output_stop;
	spout_output_info.get_properties = win_spout_output_getproperties;

	return spout_output_info;
}
