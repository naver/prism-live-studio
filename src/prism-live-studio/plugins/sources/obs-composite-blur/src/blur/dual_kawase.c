// Derived from https://github.com/FiniteSingularity/obs-composite-blur, Copyright (C) FiniteSingularity, GPL-2.0

#include "dual_kawase.h"

void set_dual_kawase_blur_types(obs_properties_t *props)
{
	obs_property_t *p = obs_properties_get(props, "blur_type");
	obs_property_list_clear(p);
	obs_property_list_add_int(p, obs_module_text(TYPE_AREA_LABEL),
				  TYPE_AREA);
}

void dual_kawase_setup_callbacks(composite_blur_filter_data_t *data)
{
	data->video_render = render_video_dual_kawase;
	data->load_effect = load_effect_dual_kawase;
	data->update = NULL;
}

void render_video_dual_kawase(composite_blur_filter_data_t *data)
{
	dual_kawase_blur(data);
}

void load_effect_dual_kawase(composite_blur_filter_data_t *filter)
{
	load_dual_kawase_down_sample_effect(filter);
	load_dual_kawase_up_sample_effect(filter);
}

gs_texture_t *down_sample(composite_blur_filter_data_t *data,
			  gs_texrender_t **render, gs_texture_t *input_texture,
			  uint32_t divisor, float ratio)
{
	gs_effect_t *effect_down = data->effect_2;
	*render = create_or_reset_texrender(*render);

	uint32_t w = data->width / divisor;
	uint32_t h = data->height / divisor;
	gs_eparam_t *image = gs_effect_get_param_by_name(effect_down, "image");
	gs_effect_set_texture(image, input_texture);

	gs_eparam_t *texel_step =
		gs_effect_get_param_by_name(effect_down, "texel_step");
	struct vec2 texel_step_size;

	texel_step_size.x = ratio / (float)w;
	texel_step_size.y = ratio / (float)h;
	gs_effect_set_vec2(texel_step, &texel_step_size);

	if (gs_texrender_begin(*render, w, h)) {
		gs_ortho(0.0f, (float)w, 0.0f, (float)h, -100.0f, 100.0f);
		while (gs_effect_loop(effect_down, "Draw"))
			gs_draw_sprite(input_texture, 0, w, h);
		gs_texrender_end(*render);
	} else {
		return NULL;
	}
	return gs_texrender_get_texture(*render);
}

gs_texture_t *up_sample(composite_blur_filter_data_t *data,
			gs_texrender_t **render, gs_texture_t *input_texture,
			uint32_t divisor, float ratio)
{
	gs_effect_t *effect_up = data->effect;
	*render = create_or_reset_texrender(*render);

	uint32_t start_w = gs_texture_get_width(input_texture);
	uint32_t start_h = gs_texture_get_height(input_texture);

	uint32_t w = data->width / divisor;
	uint32_t h = data->height / divisor;
	gs_eparam_t *image = gs_effect_get_param_by_name(effect_up, "image");
	gs_effect_set_texture(image, input_texture);

	gs_eparam_t *texel_step =
		gs_effect_get_param_by_name(effect_up, "texel_step");
	struct vec2 texel_step_size;
	texel_step_size.x = ratio / (float)start_w;
	texel_step_size.y = ratio / (float)start_h;
	gs_effect_set_vec2(texel_step, &texel_step_size);

	if (gs_texrender_begin(*render, w, h)) {
		gs_ortho(0.0f, (float)w, 0.0f, (float)h, -100.0f, 100.0f);
		while (gs_effect_loop(effect_up, "Draw"))
			gs_draw_sprite(input_texture, 0, w, h);
		gs_texrender_end(*render);
	} else {
		return NULL;
	}
	return gs_texrender_get_texture(*render);
}

gs_texture_t *mix_textures(composite_blur_filter_data_t *data,
			   gs_texture_t *base, gs_texture_t *residual,
			   float ratio)
{
	gs_effect_t *effect = data->mix_effect;
	gs_texrender_t **render = &data->kawase_mix;
	*render = create_or_reset_texrender(*render);

	uint32_t w = gs_texture_get_width(base);
	uint32_t h = gs_texture_get_height(base);

	gs_eparam_t *image = gs_effect_get_param_by_name(effect, "image");
	gs_effect_set_texture(image, base);

	gs_eparam_t *image2 = gs_effect_get_param_by_name(effect, "image2");
	gs_effect_set_texture(image2, residual);

	gs_eparam_t *ratio_param = gs_effect_get_param_by_name(effect, "ratio");
	gs_effect_set_float(ratio_param, ratio);

	if (gs_texrender_begin(*render, w, h)) {
		gs_ortho(0.0f, (float)w, 0.0f, (float)h, -100.0f, 100.0f);
		while (gs_effect_loop(effect, "Draw"))
			gs_draw_sprite(base, 0, w, h);
		gs_texrender_end(*render);
	} else {
		return NULL;
	}
	return gs_texrender_get_texture(*render);
}

static const uint32_t MIN_DOWNSAMPLE_SIZE = 2;

void release_dual_kawase(composite_blur_filter_data_t *data)
{
	for (size_t i = 0; i < OBS_COUNTOF(data->kawase_down); ++i) {
		gs_texrender_destroy(data->kawase_down[i]);
		gs_texrender_destroy(data->kawase_up[i]);
		data->kawase_down[i] = data->kawase_up[i] = NULL;
	}
	gs_texrender_destroy(data->kawase_mix);
	data->kawase_mix = NULL;
	data->kawase_width = data->kawase_height = 0;
	data->kawase_cached_passes = 0;
}

static void dual_kawase_blur(composite_blur_filter_data_t *data)
{
	gs_texture_t *texture = gs_texrender_get_texture(data->input_texrender);
	if (!texture)
		return;
	if (data->kawase_width != data->width ||
	    data->kawase_height != data->height ||
	    data->kawase_cached_passes != data->kawase_passes) {
		release_dual_kawase(data);
		data->kawase_width = data->width;
		data->kawase_height = data->height;
		data->kawase_cached_passes = data->kawase_passes;
	}
	if (data->kawase_passes <= 1) {
		data->output_texrender =
			create_or_reset_texrender(data->output_texrender);
		texrender_set_texture(texture, data->output_texrender);
		return;
	}
	if (!data->effect_2 || !data->effect)
		return;

	texture = blend_composite(texture, data);
	if (!texture)
		return;
	set_blending_parameters();

	uint32_t last_pass = 1;
	size_t level = 0;
	// Keep a distinct down/up target at each sampling size.
	for (uint32_t i = 2; i <= (uint32_t)data->kawase_passes; i *= 2) {
		if (data->width / i < MIN_DOWNSAMPLE_SIZE ||
		    data->height / i < MIN_DOWNSAMPLE_SIZE)
			break;
		texture = down_sample(data, &data->kawase_down[level++],
				      texture, i, 1.0f);
		if (!texture)
			goto done;
		last_pass = i;
	}
	uint32_t residual = (uint32_t)data->kawase_passes - last_pass;
	if (residual > 0) {
		uint32_t next_pass = last_pass * 2;
		float ratio = (float)residual / (float)(next_pass - last_pass);
		if (data->width / next_pass >= MIN_DOWNSAMPLE_SIZE &&
		    data->height / next_pass >= MIN_DOWNSAMPLE_SIZE) {
			gs_texture_t *base = texture;
			texture = down_sample(data, &data->kawase_down[level],
					      texture, next_pass, 1.0f);
			if (!texture)
				goto done;
			texture = up_sample(data, &data->kawase_up[level],
					    texture, last_pass, 1.0f);
			if (!texture)
				goto done;
			texture = mix_textures(data, base, texture, ratio);
			if (!texture)
				goto done;
		}
	}
	for (uint32_t i = last_pass / 2; i >= 1; i /= 2) {
		texture = up_sample(data, &data->kawase_up[--level], texture, i,
				    1.0f);
		if (!texture)
			goto done;
	}

	if (last_pass > 1) {
		// Only exchange full-size targets; masks and Pixelate may swap output too.
		gs_texrender_t *tmp = data->kawase_up[0];
		data->kawase_up[0] = data->output_texrender;
		data->output_texrender = tmp;
	} else {
		data->output_texrender =
			create_or_reset_texrender(data->output_texrender);
		texrender_set_texture(texture, data->output_texrender);
	}
done:
	gs_blend_state_pop();
}

static void
load_dual_kawase_down_sample_effect(composite_blur_filter_data_t *filter)
{
	if (filter->effect_2 != NULL) {
		obs_enter_graphics();
		gs_effect_destroy(filter->effect_2);
		filter->effect_2 = NULL;
		obs_leave_graphics();
	}
	const char *effect_file_path =
		"/shaders/dual_kawase_down_sample.effect";
	filter->effect_2 =
		load_shader_effect(filter->effect_2, effect_file_path);
	if (filter->effect_2) {
		size_t effect_count =
			gs_effect_get_num_params(filter->effect_2);
		for (size_t effect_index = 0; effect_index < effect_count;
		     effect_index++) {
			gs_eparam_t *param = gs_effect_get_param_by_idx(
				filter->effect_2, effect_index);
			struct gs_effect_param_info info;
			gs_effect_get_param_info(param, &info);
			if (strcmp(info.name, "uv_size") == 0) {
				filter->param_uv_size = param;
			}
		}
	}
}

static void
load_dual_kawase_up_sample_effect(composite_blur_filter_data_t *filter)
{
	if (filter->effect != NULL) {
		obs_enter_graphics();
		gs_effect_destroy(filter->effect);
		filter->effect = NULL;
		obs_leave_graphics();
	}

	const char *effect_file_path = "/shaders/dual_kawase_up_sample.effect";
	filter->effect = load_shader_effect(filter->effect, effect_file_path);
	if (filter->effect) {
		size_t effect_count = gs_effect_get_num_params(filter->effect);
		for (size_t effect_index = 0; effect_index < effect_count;
		     effect_index++) {
			gs_eparam_t *param = gs_effect_get_param_by_idx(
				filter->effect, effect_index);
			struct gs_effect_param_info info;
			gs_effect_get_param_info(param, &info);
			if (strcmp(info.name, "uv_size") == 0) {
				filter->param_uv_size = param;
			}
		}
	}
}
