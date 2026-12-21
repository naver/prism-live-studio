// Derived from https://github.com/FiniteSingularity/obs-composite-blur, Copyright (C) FiniteSingularity, GPL-2.0

#pragma once
#include <obs-module.h>

#include <util/base.h>
#include <util/dstr.h>
#include <util/darray.h>
#include <util/platform.h>

#include <stdio.h>

extern gs_texrender_t *create_or_reset_texrender(gs_texrender_t *render);
extern gs_texrender_t *
create_or_reset_texrender_with_format(gs_texrender_t *render,
				      enum gs_color_format format);
extern void set_blending_parameters();
extern void set_render_parameters();
void texrender_set_texture(gs_texture_t *source, gs_texrender_t *dest);
extern bool add_source_to_list(void *data, obs_source_t *source);
gs_effect_t *load_shader_effect(gs_effect_t *effect,
				const char *effect_file_path);
extern char *load_shader_from_file(const char *file_name);