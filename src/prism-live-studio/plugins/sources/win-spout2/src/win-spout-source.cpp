/**
 * Copyright Off World Live Ltd (https://offworld.live), 2019-2021
 *
 * and licenced under the GPL v2 (https://www.gnu.org/licenses/old-licenses/gpl-2.0.en.html)
 *
 * Many thanks to authors of https://github.com/baffler/OBS-OpenVR-Input-Plugin which
 * was used as guidance to working with the OBS Studio APIs
 */

#include <obs-module.h>
#include <graphics/vec4.h>
#include "win-spout.h"

#include "SpoutLibrary.h"

#define debug(message, ...) PLS_DEBUG(SPOUT_LOG_MODULE, "[%s] " message, obs_source_get_name(context->source), ##__VA_ARGS__)
#define info(message, ...) PLS_INFO(SPOUT_LOG_MODULE, "[%s] " message, obs_source_get_name(context->source), ##__VA_ARGS__)
#define warn(message, ...) PLS_WARN(SPOUT_LOG_MODULE, "[%s] " message, obs_source_get_name(context->source), ##__VA_ARGS__)

#define SPOUT_SENDER_LIST "spoutsenders"
#define USE_FIRST_AVAILABLE_SENDER "usefirstavailablesender"
#define SPOUT_TICK_SPEED_LIMIT "tickspeedlimit"
#define SPOUT_COMPOSITE_MODE "compositemode"

#define COMPOSITE_MODE_OPAQUE 1
#define COMPOSITE_MODE_ALPHA 2
#define COMPOSITE_MODE_DEFAULT 3
#define COMPOSITE_MODE_PREMULTIPLIED 4

struct spout_source {
	obs_source_t *source;
	char senderName[256];
	bool useFirstSender;
	gs_texture_t *texture;
	HANDLE dxHandle;
	DWORD dxFormat;
	ULONGLONG lastCheckTick;
	int width;
	int height;
	bool initialized;
	ULONGLONG tick_speed_limit;
	ULONGLONG composite_mode;
	int spout_status;
	int render_status;
	int tick_status;
	SPOUTHANDLE spout_receiver_ptr;
	gs_texture_t *copy_texture;
	bool linear_sample;
	gs_texrender_t *alpha_straight_texrender;
};

/**
 * Writes sender texture details (width & height) to the context
 * @return bool success
 */
static bool win_spout_source_store_sender_info(spout_source *context)
{
	if (context->spout_receiver_ptr == NULL) {
		return false;
	}

	unsigned int width, height;
	// get info about this active sender:
	if (!context->spout_receiver_ptr->GetSenderInfo(context->senderName, width, height, context->dxHandle, context->dxFormat)) {
		return false;
	}

	context->width = width;
	context->height = height;
	return true;
}

static void win_spout_resolve_draw_texture(spout_source *context, gs_texture_t **out_tex)
{
	gs_texture_t *tex = context->texture;
	if (context->copy_texture && tex) {
		gs_copy_texture(context->copy_texture, tex);
		tex = context->copy_texture;
	}
	*out_tex = tex;
}

static void win_spout_draw_effect_color_managed(gs_effect_t *effect, gs_texture_t *texture, bool allow_transparency, bool linear_sample, bool manage_blend_state)
{
	gs_eparam_t *const image = gs_effect_get_param_by_name(effect, "image");
	const enum gs_color_space current_space = gs_get_color_space();
	const enum gs_color_format tex_format = gs_texture_get_color_format(texture);
	enum gs_color_space source_space = GS_CS_SRGB;
	bool is_10a2_compressed = false;
	if (tex_format == GS_R10G10B10A2) {
		is_10a2_compressed = true;
		source_space = GS_CS_SRGB_16F;
	} else if (tex_format == GS_RGBA16F) {
		source_space = GS_CS_709_SCRGB;
	}

	const char *tech_name = "Draw";
	float multiplier = 1.f;

	switch (source_space) {
	case GS_CS_SRGB:
		switch (current_space) {
		case GS_CS_SRGB:
			if (allow_transparency && !linear_sample)
				tech_name = "DrawSrgbDecompress";
			break;
		case GS_CS_SRGB_16F:
		case GS_CS_709_EXTENDED:
			if (!linear_sample)
				tech_name = "DrawSrgbDecompress";
			break;
		case GS_CS_709_SCRGB:
			if (linear_sample)
				tech_name = "DrawMultiply";
			else
				tech_name = "DrawSrgbDecompressMultiply";
			multiplier = obs_get_video_sdr_white_level() / 80.f;
			break;
		}
		break;
	case GS_CS_SRGB_16F:
		linear_sample = true;
		switch (current_space) {
		case GS_CS_SRGB:
		case GS_CS_SRGB_16F:
		case GS_CS_709_EXTENDED:
			tech_name = is_10a2_compressed ? "DrawSrgbDecompress" : "Draw";
			break;
		case GS_CS_709_SCRGB:
			tech_name = is_10a2_compressed ? "DrawSrgbDecompressMultiply" : "DrawMultiply";
			multiplier = obs_get_video_sdr_white_level() / 80.f;
			break;
		}
		break;
	case GS_CS_709_EXTENDED:
		linear_sample = true;
		break;
	case GS_CS_709_SCRGB:
		linear_sample = true;
		switch (current_space) {
		case GS_CS_SRGB:
		case GS_CS_SRGB_16F:
			tech_name = "DrawMultiplyTonemap";
			multiplier = 80.f / obs_get_video_sdr_white_level();
			break;
		case GS_CS_709_EXTENDED:
			tech_name = "DrawMultiply";
			multiplier = 80.f / obs_get_video_sdr_white_level();
			break;
		case GS_CS_709_SCRGB:
			break;
		}
		break;
	}

	while (gs_effect_loop(effect, tech_name)) {
		const bool previous = gs_framebuffer_srgb_enabled();
		gs_enable_framebuffer_srgb(allow_transparency || linear_sample);
		if (manage_blend_state) {
			gs_blend_state_push();
			gs_enable_blending(allow_transparency);
			gs_blend_function_separate(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA, GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
		}
		if (linear_sample)
			gs_effect_set_texture_srgb(image, texture);
		else
			gs_effect_set_texture(image, texture);
		gs_effect_set_float(gs_effect_get_param_by_name(effect, "multiplier"), multiplier);
		gs_draw_sprite(texture, 0, 0, 0);
		if (manage_blend_state)
			gs_blend_state_pop();
		gs_enable_framebuffer_srgb(previous);
	}
}

/* Intermediate RT for ALPHA pass1: avoid quantizing HDR / 10-bit sources to 8-bit BGRA. */
static enum gs_color_format win_spout_alpha_pass1_intermediate_format(gs_texture_t *draw_tex)
{
	const enum gs_color_format f = gs_texture_get_color_format(draw_tex);
	switch (f) {
	case GS_RGBA16F:
	case GS_R10G10B10A2:
		return GS_RGBA16F;
	default:
		return GS_BGRA;
	}
}

/* Pass1: premultiplied RGB -> straight alpha (premultiplied_alpha.effect). Pass2 uses win_spout_draw_effect_color_managed. */
static gs_texture_t *win_spout_alpha_pass1_premultiplied_to_straight(spout_source *context, gs_texture_t *draw_tex, bool linear_sample)
{
	const enum gs_color_format need_fmt = win_spout_alpha_pass1_intermediate_format(draw_tex);
	if (context->alpha_straight_texrender) {
		if (gs_texrender_get_format(context->alpha_straight_texrender) != need_fmt) {
			gs_texrender_destroy(context->alpha_straight_texrender);
			context->alpha_straight_texrender = NULL;
		}
	}
	if (!context->alpha_straight_texrender) {
		context->alpha_straight_texrender = gs_texrender_create(need_fmt, GS_ZS_NONE);
		if (!context->alpha_straight_texrender) {
			warn("failed to create Spout alpha straight texrender");
			return NULL;
		}
	}

	const uint32_t cx = gs_texture_get_width(draw_tex);
	const uint32_t cy = gs_texture_get_height(draw_tex);
	if (!cx || !cy)
		return NULL;

	gs_texrender_reset(context->alpha_straight_texrender);
	if (!gs_texrender_begin(context->alpha_straight_texrender, cx, cy))
		return NULL;

	struct vec4 clear_color;
	vec4_set(&clear_color, 0.f, 0.f, 0.f, 0.f);
	gs_clear(GS_CLEAR_COLOR, &clear_color, 1.f, 0);
	gs_ortho(0.f, (float)cx, 0.f, (float)cy, -100.f, 100.f);

	gs_blend_state_push();
	gs_enable_blending(false);

	gs_effect_t *pm_effect = obs_get_base_effect(OBS_EFFECT_PREMULTIPLIED_ALPHA);
	gs_eparam_t *const img = gs_effect_get_param_by_name(pm_effect, "image");

	const bool prev_fb_srgb = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(linear_sample);
	if (linear_sample)
		gs_effect_set_texture_srgb(img, draw_tex);
	else
		gs_effect_set_texture(img, draw_tex);

	while (gs_effect_loop(pm_effect, "Draw"))
		gs_draw_sprite(draw_tex, 0, 0, 0);

	gs_enable_framebuffer_srgb(prev_fb_srgb);
	gs_blend_state_pop();

	gs_texrender_end(context->alpha_straight_texrender);
	return gs_texrender_get_texture(context->alpha_straight_texrender);
}

static void win_spout_source_init(void *data, bool forced = false)
{
	struct spout_source *context = (spout_source *)data;
	if (context->initialized) {
		context->spout_status = 0;
		return;
	}

	ULONG64 tickDelta = GetTickCount64() - context->lastCheckTick;

	if (tickDelta < context->tick_speed_limit && !forced) {
		return;
	}
	context->lastCheckTick = GetTickCount64();

	if (context->spout_receiver_ptr == NULL) {
		if (context->spout_status != -1) {
			warn("Spout pointer didn't exist");
			context->spout_status = -1;
		}
		return;
	}

	int totalSenders = context->spout_receiver_ptr->GetSenderCount();

	if (totalSenders == 0) {
		if (context->spout_status != -2) {
			info("No active Spout cameras");
			context->spout_status = -2;
		}
		return;
	}

	if (context->useFirstSender) {
		if (context->spout_receiver_ptr->GetSender(0, context->senderName)) {
			if (!context->spout_receiver_ptr->SetActiveSender(context->senderName)) {
				if (context->spout_status != -4) {
					info("WoW , i can't set active sender as %s", context->senderName);
					context->spout_status = -4;
				}
				return;
			}
		} else {
			if (context->spout_status != -3) {
				info("Strange , there is a sender without name ?");
				context->spout_status = -3;
			}
			return;
		}
	} else {
		int index;
		char senderName[256];
		bool exists = false;
		// then get the name of each sender from SPOUT
		for (index = 0; index < totalSenders; index++) {
			if (context->spout_receiver_ptr->GetSender(index, senderName) && strcmp(senderName, context->senderName) == 0) {
				exists = true;
				break;
			}
		}
		if (!exists) {
			if (context->spout_status != -5) {
				info("Sorry, Sender Name %s not found", context->senderName);
				context->spout_status = -5;
			}
			return;
		} else {
			context->spout_status = 0;
		}
	}

	info("Getting info for sender %s", context->senderName);
	if (!win_spout_source_store_sender_info(context)) {
		warn("Named %s sender not found", context->senderName);
		return;
	} else {
		info("Sender %s is of dimensions %d x %d", context->senderName, context->width, context->height);
	};

	obs_enter_graphics();
	gs_texture_destroy(context->texture);
	gs_texture_destroy(context->copy_texture);
	context->copy_texture = NULL;
	context->texture = gs_texture_open_shared((uint32_t)(uintptr_t)context->dxHandle);
	if (context->texture) {
		const enum gs_color_format tex_format = gs_texture_get_color_format(context->texture);
		const enum gs_color_format gen_format = gs_generalize_format(tex_format);
		context->linear_sample = (gen_format == tex_format);
		if (!context->linear_sample) {
			const uint32_t tex_cx = gs_texture_get_width(context->texture);
			const uint32_t tex_cy = gs_texture_get_height(context->texture);
			context->copy_texture = gs_texture_create(tex_cx, tex_cy, gen_format, 1, NULL, 0);
			if (!context->copy_texture) {
				warn("failed to create Spout copy texture; HDR/sRGB path may look wrong");
				context->linear_sample = true;
			}
		}
	} else {
		context->linear_sample = true;
	}
	obs_leave_graphics();

	// keep uninitialized so tick() retries instead of staying black forever
	if (!context->texture) {
		warn("Failed to open shared texture for sender %s", context->senderName);
		return;
	}

	context->initialized = true;
}

static void win_spout_source_deinit(void *data)
{
	struct spout_source *context = (spout_source *)data;
	context->initialized = false;
	if (context->texture || context->copy_texture || context->alpha_straight_texrender) {
		obs_enter_graphics();
		if (context->alpha_straight_texrender) {
			gs_texrender_destroy(context->alpha_straight_texrender);
			context->alpha_straight_texrender = NULL;
		}
		gs_texture_destroy(context->texture);
		context->texture = NULL;
		gs_texture_destroy(context->copy_texture);
		context->copy_texture = NULL;
		obs_leave_graphics();
	}
}

static void win_spout_source_update(void *data, obs_data_t *settings)
{
	struct spout_source *context = (spout_source *)data;

	auto selectedSender = obs_data_get_string(settings, SPOUT_SENDER_LIST);

	if (strcmp(selectedSender, USE_FIRST_AVAILABLE_SENDER) == 0) {
		context->useFirstSender = true;
	} else {
		context->useFirstSender = false;
		memset(context->senderName, 0, sizeof(context->senderName));
		// bounded copy: selectedSender comes from scene-collection JSON and may exceed the buffer
		strncpy(context->senderName, selectedSender, sizeof(context->senderName) - 1);
	}

	auto selectedSpeed = obs_data_get_int(settings, SPOUT_TICK_SPEED_LIMIT);
	context->tick_speed_limit = selectedSpeed;

	auto compositeMode = obs_data_get_int(settings, SPOUT_COMPOSITE_MODE);
	context->composite_mode = compositeMode;

	if (context->initialized) {
		win_spout_source_deinit(data);
		win_spout_source_init(data);
	}
}

static const char *win_spout_source_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("sourcename");
}

// Create our context struct which will be passed to each
// of the plugin functions as void *data
static void *win_spout_source_create(obs_data_t *settings, obs_source_t *source)
{
	struct spout_source *context = (spout_source *)bzalloc(sizeof(spout_source));
	// set source before the first info() log: the macro reads
	// obs_source_get_name(context->source)
	context->source = source;
	info("initialising spout source");
	context->spout_receiver_ptr = GetSpout();
	context->useFirstSender = true;
	context->initialized = false;
	context->tick_speed_limit = 0;
	context->texture = NULL;
	context->copy_texture = NULL;
	context->linear_sample = true;
	context->alpha_straight_texrender = NULL;
	context->dxHandle = NULL;
	context->initialized = false;

	// set default size to 0
	// set the initial size as 0x0 until we
	// have the actual dimensions from SPOUT
	context->width = context->height = 0;

	win_spout_source_update(context, settings);
	return context;
}

static void win_spout_source_destroy(void *data)
{
	struct spout_source *context = (spout_source *)data;

	win_spout_source_deinit(data);

	if (context->spout_receiver_ptr != NULL) {
		context->spout_receiver_ptr->Release();
		context->spout_receiver_ptr = nullptr;
	}

	bfree(context);
}

static void win_spout_source_defaults(obs_data_t *settings)
{
	obs_data_set_default_string(settings, SPOUT_SENDER_LIST, USE_FIRST_AVAILABLE_SENDER);
	obs_data_set_default_int(settings, "tickspeedlimit", 100);
}

static void win_spout_source_show(void *data)
{
	win_spout_source_init(data, true); // When showing do forced init without delay
}

static void win_spout_source_hide(void *data)
{
	win_spout_source_deinit(data);
}

static uint32_t win_spout_source_getwidth(void *data)
{
	struct spout_source *context = (spout_source *)data;
	return context->width;
}

static uint32_t win_spout_source_getheight(void *data)
{
	struct spout_source *context = (spout_source *)data;
	return context->height;
}

static enum gs_color_space win_spout_source_get_color_space(void *data, size_t count, const enum gs_color_space *preferred_spaces)
{
	struct spout_source *context = (spout_source *)data;
	enum gs_color_space capture_space = GS_CS_SRGB;

	if (context->texture) {
		const enum gs_color_format format = gs_texture_get_color_format(context->texture);
		if (format == GS_RGBA16F) {
			for (size_t i = 0; i < count; ++i) {
				if (preferred_spaces[i] == GS_CS_709_SCRGB)
					return GS_CS_709_SCRGB;
			}
			capture_space = GS_CS_709_EXTENDED;
		} else if (format == GS_R10G10B10A2) {
			for (size_t i = 0; i < count; ++i) {
				if (preferred_spaces[i] == GS_CS_SRGB_16F)
					return GS_CS_SRGB_16F;
			}
			capture_space = GS_CS_709_EXTENDED;
		}
	}

	enum gs_color_space space = capture_space;
	for (size_t i = 0; i < count; ++i) {
		const enum gs_color_space preferred_space = preferred_spaces[i];
		space = preferred_space;
		if (preferred_space == capture_space)
			break;
	}

	return space;
}

static void win_spout_source_render(void *data, gs_effect_t *effect)
{
	struct spout_source *context = (spout_source *)data;

	// tried to initialise again
	// but failed, so we exit
	if (!context->initialized) {
		if (context->render_status != -1) {
			debug("uninit'd");
			context->render_status = -1;
		}
		return;
	}

	if (!context->texture) {
		if (context->render_status != -2) {
			debug("no texture");
			context->render_status = -2;
		}
		return;
	}

	if (context->render_status != 0) {
		info("rendering context->texture");
		context->render_status = 0;
	}

	gs_texture_t *draw_tex = NULL;
	win_spout_resolve_draw_texture(context, &draw_tex);
	if (!draw_tex)
		return;

	bool linear_sample = context->linear_sample;
	if (context->copy_texture && draw_tex == context->copy_texture)
		linear_sample = true;

	switch (context->composite_mode) {
	case COMPOSITE_MODE_OPAQUE:
		effect = obs_get_base_effect(OBS_EFFECT_OPAQUE);
		win_spout_draw_effect_color_managed(effect, draw_tex, false, linear_sample, true);
		break;
	case COMPOSITE_MODE_ALPHA: {
		effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
		gs_texture_t *const straight_tex = win_spout_alpha_pass1_premultiplied_to_straight(context, draw_tex, linear_sample);
		if (straight_tex) {
			const enum gs_color_format mf = gs_texture_get_color_format(straight_tex);
			const bool linear_gc = (gs_generalize_format(mf) == mf);
			win_spout_draw_effect_color_managed(effect, straight_tex, true, linear_gc, true);
		} else {
			warn("Spout alpha pass1 failed; using premultiplied blend fallback");
			gs_blend_state_push();
			gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
			win_spout_draw_effect_color_managed(effect, draw_tex, true, linear_sample, false);
			gs_blend_state_pop();
		}
		break;
	}
	case COMPOSITE_MODE_DEFAULT:
		effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
		win_spout_draw_effect_color_managed(effect, draw_tex, true, linear_sample, true);
		break;
	case COMPOSITE_MODE_PREMULTIPLIED:
		effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
		gs_blend_state_push();
		gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
		win_spout_draw_effect_color_managed(effect, draw_tex, true, linear_sample, false);
		gs_blend_state_pop();
		break;
	default:
		effect = obs_get_base_effect(OBS_EFFECT_OPAQUE);
		win_spout_draw_effect_color_managed(effect, draw_tex, false, linear_sample, true);
		break;
	}
}

/**
 * Updates sender texture details on the context
 * and works out whether any of this data has changed
 *
 * @return bool sender data has changed
 */
static bool win_spout_sender_has_changed(spout_source *context)
{
	// no receiver (SpoutLibrary init failed): nothing to compare, let
	// win_spout_source_init report the missing pointer instead
	if (context->spout_receiver_ptr == NULL) {
		return false;
	}

	DWORD oldFormat = context->dxFormat;
	auto oldWidth = context->width;
	auto oldHeight = context->height;

	if (!win_spout_source_store_sender_info(context)) {
		// assume that if it fails, it has changed
		// ie sender no longer exists
		return true;
	}
	if (context->width != oldWidth || context->height != oldHeight || oldFormat != context->dxFormat) {
		return true;
	}
	return false;
}

static void win_spout_source_tick(void *data, float seconds)
{
	UNUSED_PARAMETER(seconds);

	struct spout_source *context = (spout_source *)data;

	if (!obs_source_showing(context->source)) {
		return;
	}

	if (win_spout_sender_has_changed(context)) {
		if (context->tick_status != -1) {
			info("Sender %s has changed / gone away. Resetting ", context->senderName);
			context->tick_status = -1;
		}
		context->initialized = false;
		win_spout_source_deinit(data);
		win_spout_source_init(data);
		return;
	}
	if (!context->initialized) {
		if (context->tick_status != -2) {
			context->tick_status = -2;
		}
		win_spout_source_init(data);
	}
	if (context->tick_status != 0) {
		context->tick_status = 0;
	}
}

static void fill_senders(SPOUTHANDLE spoutptr, obs_property_t *list)
{
	// clear the list first
	obs_property_list_clear(list);

	// first option in the list should be "Take whatever is available"
	obs_property_list_add_string(list, obs_module_text("usefirstavailablesender"), USE_FIRST_AVAILABLE_SENDER);
	if (spoutptr == NULL) {
		return;
	}
	int totalSenders = spoutptr->GetSenderCount();
	if (totalSenders == 0) {
		return;
	}
	int index;
	char senderName[256];
	// then get the name of each sender from SPOUT
	for (index = 0; index < totalSenders; index++) {
		if (spoutptr->GetSender(index, senderName)) {
			obs_property_list_add_string(list, senderName, senderName);
		}
	}
}

// initialise the gui fields
static obs_properties_t *win_spout_properties(void *data)
{
	struct spout_source *context = (spout_source *)data;

	obs_properties_t *props = obs_properties_create();

	obs_property_t *sender_list = obs_properties_add_list(props, SPOUT_SENDER_LIST, obs_module_text("spoutsenders"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);

	fill_senders(context->spout_receiver_ptr, sender_list);

	obs_property_t *composite_mode_list = obs_properties_add_list(props, SPOUT_COMPOSITE_MODE, obs_module_text("compositemode"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);

	// composite mode default selection is COMPOSITE_MODE_DEFAULT
	obs_property_list_add_int(composite_mode_list, obs_module_text("compositemodedefault"), COMPOSITE_MODE_DEFAULT);
	obs_property_list_add_int(composite_mode_list, obs_module_text("compositemodeopaque"), COMPOSITE_MODE_OPAQUE);
	obs_property_list_add_int(composite_mode_list, obs_module_text("compositemodealpha"), COMPOSITE_MODE_ALPHA);

	obs_property_list_add_int(composite_mode_list, obs_module_text("compositemodepremultiplied"), COMPOSITE_MODE_PREMULTIPLIED);

	obs_property_t *tick_speed_limit_list = obs_properties_add_list(props, SPOUT_TICK_SPEED_LIMIT, obs_module_text("tickspeedlimit"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(tick_speed_limit_list, obs_module_text("tickspeedcrazy"), 1);
	obs_property_list_add_int(tick_speed_limit_list, obs_module_text("tickspeedfast"), 100);
	obs_property_list_add_int(tick_speed_limit_list, obs_module_text("tickspeednormal"), 500);
	obs_property_list_add_int(tick_speed_limit_list, obs_module_text("tickspeedslow"), 1000);

	return props;
}

struct obs_source_info create_spout_source_info()
{
	struct obs_source_info spout_source_info = {};
	spout_source_info.id = "spout_capture";
	spout_source_info.type = OBS_SOURCE_TYPE_INPUT;
	spout_source_info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_SRGB;
	spout_source_info.get_name = win_spout_source_get_name;
	spout_source_info.create = win_spout_source_create;
	spout_source_info.destroy = win_spout_source_destroy;
	spout_source_info.update = win_spout_source_update;
	spout_source_info.get_defaults = win_spout_source_defaults;
	spout_source_info.show = win_spout_source_show;
	spout_source_info.hide = win_spout_source_hide;
	spout_source_info.get_width = win_spout_source_getwidth;
	spout_source_info.get_height = win_spout_source_getheight;

	spout_source_info.video_render = win_spout_source_render;
	spout_source_info.video_tick = win_spout_source_tick;
	spout_source_info.get_properties = win_spout_properties;
	spout_source_info.get_dark_icon = [](void *) -> const char * { return obs_module_file("resources/images/Dark/Dark.svg"); };
	spout_source_info.get_light_icon = [](void *) -> const char * { return obs_module_file("resources/images/Light/Light.svg"); };
	spout_source_info.icon_type = OBS_ICON_TYPE_CUSTOM;
	spout_source_info.video_get_color_space = win_spout_source_get_color_space;

	return spout_source_info;
}
