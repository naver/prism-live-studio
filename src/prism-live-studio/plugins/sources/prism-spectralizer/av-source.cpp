/*************************************************************************
 * This file is part of spectralizer
 * github.con/univrsal/spectralizer
 * Copyright 2020 univrsal <universailp@web.de>.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, version 2 of the License.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *************************************************************************/

#include "av-source.hpp"
#include "av-bar-renderer.hpp"
#include "av-util.hpp"
#include "util/platform.h"

#include "av-audio-capture.hpp"
#include "obs-frontend-api.h"
#include <obs-module.h>
#include <map>
#include <algorithm>
#include <vector>
#include <libutils-api.h>
#include <liblog.h>
#include <obs.hpp>
#include <QString>

// new property-window architecture: replace the PRISM
// pls_properties panel + register_pls_source_info with a single button that opens a
// PLSSourcePropertyDialog subclass (mirrors prism-text-template-source final form).
#include "pls-source.h"
#include "Enums.h"
#include "source-property-dialog.hpp"
#include "properties/av-properties-dialog.hpp"

static const int MARGIN = 20;

// One enumeration behind both the picker and the default pick,
// so the two can no longer disagree — "the picker offers a Media Source but a new source still
// defaults to No Source" is exactly what  reports.
//
// The predicate is v5.1.3's picker predicate (prism-visualizer-source.cpp's add_source): an INPUT
// source carrying OBS_SOURCE_AUDIO that is currently audio-active. Global devices (Desktop Audio,
// Mic/Aux) are non-private INPUT sources, so obs_enum_sources already yields them; the channel 1..6
// scan this function used to do was both redundant and, when the globals were disabled, the reason
// the fallback came back empty.
//
// Only get_output_flags / audio_active / get_name / active / get_private_settings are called from
// inside the enum callback; none of them takes obs->data.sources_mutex, which obs_enum_sources holds
// across the callback.
namespace {
struct audio_source_candidate {
	std::string name;
	/* v5.1.3 seeded the default from the Audio Mixer's first control, and ActivateAudioSource()
	 * only put a source there when it was active in the program and not hidden in the mixer. */
	bool mixer_eligible = false;
};

std::vector<audio_source_candidate> collectAudioSourceCandidates(const obs_source_t *self)
{
	struct collector {
		const obs_source_t *self;
		std::vector<audio_source_candidate> candidates;
	} ctx{self, {}};

	obs_enum_sources(
		[](void *param, obs_source_t *src) {
			auto *c = static_cast<collector *>(param);
			if (!src || src == c->self)
				return true;
			if ((obs_source_get_output_flags(src) & OBS_SOURCE_AUDIO) == 0)
				return true;
			if (!obs_source_audio_active(src))
				return true;
			const char *name = obs_source_get_name(src);
			if (!name || !*name)
				return true;

			OBSDataAutoRelease priv = obs_source_get_private_settings(src);
			const bool mixerHidden = obs_data_get_bool(priv, "mixer_hidden");
			c->candidates.push_back({name, obs_source_active(src) && !mixerHidden});
			return true;
		},
		&ctx);

	return ctx.candidates;
}
} // namespace

std::vector<std::string> audioSourcePickerNames(const obs_source_t *self)
{
	std::vector<std::string> names;
	for (const auto &candidate : collectAudioSourceCandidates(self))
		names.push_back(candidate.name);
	// Ascending byte order, matching v5.1.3's sorted insert into the obs_property_list (std::string
	// operator<, so upper-case names come first). Deliberately not a locale/case-insensitive sort:
	// the picker order is reproduced as-is.
	std::sort(names.begin(), names.end());
	return names;
}

std::string defaultAudioSourceName(const obs_source_t *self)
{
	// v5.1.3's PLSMixerOrderHelper::Insert() kept globals and scene sources in ONE list ordered by
	// QString::localeAwareCompare(name), so a source named "a" precedes "Desktop Audio" — and
	// updateSpectralizerAudioSources() seeded from that list's front(). This frontend runs upstream's new
	// AudioMixer, which pins globals ahead of everything by sort weight and lives in the frontend out
	// of the plugin's reach, so the old order is recomputed here instead of read off the mixer.
	std::string best;
	for (const auto &candidate : collectAudioSourceCandidates(self)) {
		if (!candidate.mixer_eligible)
			continue;
		if (best.empty() || QString::fromStdString(candidate.name).localeAwareCompare(QString::fromStdString(best)) < 0)
			best = candidate.name;
	}
	return best;
}

void rememberDefaultAudioSourceName(obs_source_t *source, const std::string &name)
{
	// v5.1.3's set_private_data("set_default_audio_source") stored the seeded name on the source, and
	// "default_properties" restored *that* name rather than re-picking a device. Written even when
	// empty (no eligible source), same as the original.
	if (!source)
		return;
	OBSDataAutoRelease priv = obs_source_get_private_settings(source);
	obs_data_set_string(priv, S_DEFAULT_AUDIO_SOURCE, name.c_str());
}

bool audioSourceExistsByName(const std::string &name, const obs_source_t *self)
{
	// Existence, not "currently producing audio": the remembered default must survive a paused media
	// file or a momentarily silent source, which audioSourcePickerNames() filters out. loadState()
	// already re-adds such a name to the combo, so restoring it still round-trips.
	// obs_get_source_by_name takes obs->data.sources_mutex, so unlike the other helpers here this one
	// must never be called from inside an obs_enum_sources callback.
	if (name.empty())
		return false;
	OBSSourceAutoRelease found = obs_get_source_by_name(name.c_str());
	obs_source_t *raw = found;
	if (!raw || raw == self)
		return false;
	return (obs_source_get_output_flags(raw) & OBS_SOURCE_AUDIO) != 0;
}

std::string rememberedDefaultAudioSourceName(obs_source_t *source)
{
	if (!source)
		return {};
	OBSDataAutoRelease priv = obs_source_get_private_settings(source);
	return obs_data_get_string(priv, S_DEFAULT_AUDIO_SOURCE);
}

/*
Audio Visualization Related Resources.
*/
PLSVisualizerResource::PLSVisualizerResource()
{
	signal_handler_connect_ref(obs_get_signal_handler(), "source_create", source_changed, &this->create_type);
	signal_handler_connect_ref(obs_get_signal_handler(), "source_destroy", source_changed, &this->destroy_type);
	signal_handler_connect_ref(obs_get_signal_handler(), "source_rename", source_changed, &this->rename_type);

	solid_rgb[solid_color::SOLID_COLOR_0] = C_SOLID_COLOR_0;
	solid_rgb[solid_color::SOLID_COLOR_1] = C_SOLID_COLOR_1;
	solid_rgb[solid_color::SOLID_COLOR_2] = C_SOLID_COLOR_2;
	solid_rgb[solid_color::SOLID_COLOR_3] = C_SOLID_COLOR_3;
	solid_rgb[solid_color::SOLID_COLOR_4] = C_SOLID_COLOR_4;
	solid_rgb[solid_color::SOLID_COLOR_5] = C_SOLID_COLOR_5;
	solid_rgb[solid_color::SOLID_COLOR_6] = C_SOLID_COLOR_6;
	solid_rgb[solid_color::SOLID_COLOR_7] = C_SOLID_COLOR_7;
	solid_rgb[solid_color::SOLID_COLOR_8] = C_SOLID_COLOR_8;
	solid_rgb[solid_color::SOLID_COLOR_9] = C_SOLID_COLOR_9;
	solid_rgb[solid_color::SOLID_COLOR_10] = C_SOLID_COLOR_10;
	solid_rgb[solid_color::SOLID_COLOR_11] = C_SOLID_COLOR_11;
	solid_rgb[solid_color::SOLID_COLOR_12] = C_SOLID_COLOR_12;

	gradient_texture[gradient_color::GRADIENT_COLOR_0].store(nullptr);
	gradient_texture[gradient_color::GRADIENT_COLOR_1].store(nullptr);
	gradient_texture[gradient_color::GRADIENT_COLOR_2].store(nullptr);
	gradient_texture[gradient_color::GRADIENT_COLOR_3].store(nullptr);
	gradient_texture[gradient_color::GRADIENT_COLOR_4].store(nullptr);
	gradient_load_state[gradient_color::GRADIENT_COLOR_0] = GradientLoadState::Unloaded;
	gradient_load_state[gradient_color::GRADIENT_COLOR_1] = GradientLoadState::Unloaded;
	gradient_load_state[gradient_color::GRADIENT_COLOR_2] = GradientLoadState::Unloaded;
	gradient_load_state[gradient_color::GRADIENT_COLOR_3] = GradientLoadState::Unloaded;
	gradient_load_state[gradient_color::GRADIENT_COLOR_4] = GradientLoadState::Unloaded;
}

void PLSVisualizerResource::ensureGradientTextureLoaded(gradient_color mode)
{
	std::unique_lock<std::mutex> lock(gradient_mutex);
	if (gradient_load_state[mode] != GradientLoadState::Unloaded)
		return;

	auto &gradient_thread = gradient_threads[mode];
	std::thread previous_thread;
	if (gradient_thread.joinable()) {
		// A finished worker remains joinable until it is joined. Move it out before
		// waiting so another retry cannot assign to a joinable std::thread.
		previous_thread = std::move(gradient_thread);
		gradient_load_state[mode] = GradientLoadState::Loading;
		lock.unlock();
		previous_thread.join();
		lock.lock();

		if (gradient_releasing || visualizer_instance_count == 0)
			return;
	}

	gradient_load_state[mode] = GradientLoadState::Loading;
	try {
		gradient_thread = std::thread([this, mode] {
		struct ImageData {
			uint8_t *data = nullptr;
			uint32_t cx = 0;
			uint32_t cy = 0;
			enum gs_color_format format;
		};
		struct GradientUploadRequest {
			PLSVisualizerResource *resource;
			gradient_color mode;
			ImageData image;
		};
		const char *relative_path = nullptr;
		switch (mode) {
		case gradient_color::GRADIENT_COLOR_0:
			relative_path = P_GRADIENT_MODE_0;
			break;
		case gradient_color::GRADIENT_COLOR_1:
			relative_path = P_GRADIENT_MODE_1;
			break;
		case gradient_color::GRADIENT_COLOR_2:
			relative_path = P_GRADIENT_MODE_2;
			break;
		case gradient_color::GRADIENT_COLOR_3:
			relative_path = P_GRADIENT_MODE_3;
			break;
		case gradient_color::GRADIENT_COLOR_4:
			relative_path = P_GRADIENT_MODE_4;
			break;
		}

		ImageData image;
		if (relative_path) {
			char *path = obs_module_file(relative_path);
			uint32_t cx = 0;
			uint32_t cy = 0;
			enum gs_color_format format;
			uint8_t *data = gs_create_texture_file_data(path, &format, &cx, &cy);
			image = {std::move(data), cx, cy, format};
			bfree(path);
		}

		obs_queue_task(
			OBS_TASK_GRAPHICS,
			[](void *param) {
				std::unique_ptr<GradientUploadRequest> request(static_cast<GradientUploadRequest *>(param));
				auto resource = request->resource;
				obs_enter_graphics();
				const auto mode = request->mode;
				ImageData &image = request->image;
				bool texture_loaded = false;
				if (image.data) {
					gs_texture_t *tex = gs_texture_create(image.cx, image.cy, image.format, 1, (const uint8_t **)&image.data, 0);
					texture_loaded = tex != nullptr;
					resource->gradient_texture[mode].store(tex);
					bfree(image.data);
				}
				obs_leave_graphics();

				std::lock_guard<std::mutex> lock(resource->gradient_mutex);
				if (resource->gradient_load_state[mode] == GradientLoadState::Loading)
					resource->gradient_load_state[mode] = texture_loaded ? GradientLoadState::Ready : GradientLoadState::Unloaded;
			},
			new GradientUploadRequest{this, mode, image}, false);
		});
	} catch (...) {
		gradient_load_state[mode] = GradientLoadState::Unloaded;
	}
}

void PLSVisualizerResource::registerVisualizerInstance()
{
	std::unique_lock<std::mutex> lock(gradient_mutex);
	gradient_cv.wait(lock, [this] { return !gradient_releasing; });
	++visualizer_instance_count;
}

void PLSVisualizerResource::unregisterVisualizerInstance()
{
	bool release = false;
	{
		std::lock_guard<std::mutex> lock(gradient_mutex);
		if (visualizer_instance_count == 0)
			return;

		--visualizer_instance_count;
		if (visualizer_instance_count == 0) {
			gradient_releasing = true;
			for (auto &entry : gradient_load_state)
				entry.second = GradientLoadState::Stopping;
			release = true;
		}
	}

	if (release)
		releaseGradientTextures(false);
}

void PLSVisualizerResource::releaseGradientTextures(bool finalRelease)
{
	for (auto &entry : gradient_threads) {
		if (entry.second.joinable())
			entry.second.join();
	}

	obs_queue_task(
		OBS_TASK_GRAPHICS,
		[](void *param) {
			auto resource = static_cast<PLSVisualizerResource *>(param);
			obs_enter_graphics();
			for (auto &entry : resource->gradient_texture) {
				if (gs_texture_t *texture = entry.second.exchange(nullptr))
					gs_texture_destroy(texture);
			}
			obs_leave_graphics();
		},
		this, true);

	if (finalRelease)
		return;

	std::lock_guard<std::mutex> lock(gradient_mutex);
	for (auto &entry : gradient_load_state)
		entry.second = GradientLoadState::Unloaded;
	gradient_releasing = false;
	gradient_cv.notify_all();
}

PLSVisualizerResource::~PLSVisualizerResource()
{
	for (auto &entry : gradient_threads) {
		if (entry.second.joinable())
			entry.second.join();
	}
}

void PLSVisualizerResource::freeVisualizerResource()
{
	signal_handler_disconnect(obs_get_signal_handler(), "source_create", source_changed, &this->create_type);
	signal_handler_disconnect(obs_get_signal_handler(), "source_destroy", source_changed, &this->destroy_type);
	signal_handler_disconnect(obs_get_signal_handler(), "source_rename", source_changed, &this->rename_type);

	{
		std::lock_guard<std::mutex> lock(gradient_mutex);
		gradient_releasing = true;
		for (auto &entry : gradient_load_state)
			entry.second = GradientLoadState::Stopping;
	}

	releaseGradientTextures(true);
}

static bool update_properties(void *param, obs_source_t *source)
{
	if (!source || !param)
		return true;

	const char *id = obs_source_get_id(source);
	if (!id || strcmp(id, "prism_audio_visualizer_source"))
		return true;

	changed_source_info info = *static_cast<changed_source_info *>(param);
	if (info.type != source_event_type::SET_CREATE) {
		obs_data_t *settings = obs_source_get_settings(source);
		if (settings) {
			if (info.type == source_event_type::SET_DESTROY && !strcmp(obs_data_get_string(settings, S_AUDIO_SOURCE), info.cur_name.c_str())) {
				obs_data_set_string(settings, S_AUDIO_SOURCE, defaults::audio_source);
				obs_source_update(source, settings);
			} else if (info.type == source_event_type::SET_RENAME && !strcmp(obs_data_get_string(settings, S_AUDIO_SOURCE), info.prev_name.c_str())) {
				obs_data_set_string(settings, S_AUDIO_SOURCE, info.cur_name.c_str());
				// Mirror the SET_DESTROY branch: without obs_source_update the new name never reaches
				// the update callback, so config.audio_source_name keeps the old name and the audio
				// capture keeps retrying the stale source, stopping the spectrum after a rename.
				obs_source_update(source, settings);
			}
			obs_data_release(settings);
		}
		// The remembered default is stored by name, so a rename has to
		// follow it exactly as S_AUDIO_SOURCE does above; otherwise "Defaults" no longer recognises the
		// still-existing source and falls back to No Source. Checked separately because the remembered
		// name and the current selection are independent values.
		if (info.type == source_event_type::SET_RENAME && rememberedDefaultAudioSourceName(source) == info.prev_name)
			rememberDefaultAudioSourceName(source, info.cur_name);
	}
	obs_source_update_properties(source);
	return true;
}

void PLSVisualizerResource::source_changed(void *data, calldata_t *calldata)
{
	auto source = (obs_source_t *)calldata_ptr(calldata, "source");
	if (!source || !data)
		return;

	uint32_t flags = obs_source_get_output_flags(source);
	if (flags & OBS_SOURCE_AUDIO) {
		changed_source_info source_param;
		source_param.type = *static_cast<source_event_type *>(data);
		source_param.cur_name = obs_source_get_name(source);

		if (source_param.type == source_event_type::SET_RENAME) {
			source_param.cur_name = calldata_string(calldata, "new_name");
			source_param.prev_name = calldata_string(calldata, "prev_name");
		}

		obs_enum_sources(update_properties, &source_param);
	}
}

visualizer_source::visualizer_source(obs_source_t *source, obs_data_t *settings)
{
	config.settings = settings;
	obs_data_addref(config.settings);
	config.source = source;
	PLSVisualizerResource::Instance()->registerVisualizerInstance();
	// seed a default audio source once per instance, the first
	// time this source has an empty S_AUDIO_SOURCE (see defaultAudioSourceName() above for why this
	// lives here instead of the removed set_private_data path). The private-settings flag makes this a
	// one-shot: once set, a later deliberate "None" choice is never re-overwritten.
	// Also record the seeded name, which is what "Defaults"
	// restores — v5.1.3's set_default_audio_source stored it the same way, and stored it even when
	// empty, so an instance seeded with no candidate available restores to "No Source" rather than
	// silently acquiring a device that appeared later.
	if (*obs_data_get_string(settings, S_AUDIO_SOURCE) == '\0') {
		obs_data_t *priv = obs_source_get_private_settings(source);
		if (!obs_data_get_bool(priv, "default_audio_seeded")) {
			obs_data_set_bool(priv, "default_audio_seeded", true);
			std::string name = defaultAudioSourceName(source);
			obs_data_set_string(priv, S_DEFAULT_AUDIO_SOURCE, name.c_str());
			if (!name.empty())
				obs_data_set_string(settings, S_AUDIO_SOURCE, name.c_str());
		}
		obs_data_release(priv);
	}

	// double-click / "Properties" routes through
	// TryOpenPrismProperties, which calls this proc handler; registering it makes the source open the
	// custom PLSSourcePropertyDialog directly instead of the stock OBS property panel (mirrors
	// prism-text-template-source's open_prism_properties).
	proc_handler_t *ph = obs_source_get_proc_handler(source);
	proc_handler_add(
		ph, "void open_prism_properties()",
		[](void *data, calldata_t *) {
			auto *vs = static_cast<visualizer_source *>(data);
			if (vs)
				PLSSourcePropertyDialog::openForSource(vs->get_source());
		},
		this);

	init_params();
	update(settings);
}

void visualizer_source::destroy()
{
	// libobs invokes source destruction after active source references have drained, so under the
	// normal lifecycle this does not overlap this source's tick()/render() callbacks or form a
	// destroy/render lock cycle. Keep the same mutex here to protect the visualizer/buffer lifecycle.
	std::lock_guard<std::mutex> lock(m_render_mutex);

	visualizer.reset();
	PLSVisualizerResource::Instance()->unregisterVisualizerInstance();
	if (config.buffer) {
		bfree(config.buffer);
		config.buffer = nullptr;
	}
	if (config.capture_source) {
		obs_weak_source_release(config.capture_source);
	}
	if (config.settings)
		obs_data_release(config.settings);
}

/* Faithful port of the original per-template default seeding. The single `params` object is
 * mutated across modes (later modes intentionally inherit unset fields from earlier ones), so
 * this must run as one sequence to reproduce the exact original defaults. */
static void fill_default_params(std::map<visual_mode, visual_params> &vm_params)
{
	visual_params params;

	params.bar_mode = bar_mode::BM_BASIC;
	params.color = defaults::basic_color;
	params.bar_width = defaults::basic_width;
	params.bar_height = defaults::basic_height;
	params.bar_min_height = defaults::basic_min_height;
	params.bar_space = defaults::basic_space;
	params.detail = defaults::basic_detail;
	params.falloff_weight = defaults::falloff_weight;
	params.gravity = defaults::gravity;
	params.stereo = false;
	params.rounded_corners = false;
	params.smoothing = smooting_mode::SM_NONE;
	vm_params[visual_mode::VM_BASIC_BARS] = params;

	params.bar_mode = bar_mode::BM_FILLET;
	params.color = defaults::basic_color;
	params.bar_width = defaults::fillet_width;
	params.bar_height = defaults::fillet_height;
	params.bar_min_height = defaults::fillet_min_height;
	params.bar_space = defaults::fillet_space;
	params.detail = defaults::fillet_detail;

	params.falloff_weight = defaults::falloff_weight;
	params.gravity = defaults::gravity;
	params.stereo = true;
	params.rounded_corners = true;
	params.smoothing = smooting_mode::SM_SGS;
	vm_params[visual_mode::VM_FILLET_BARS] = params;

	params.bar_mode = bar_mode::BM_LINEAR;
	params.solid_mode = solid_color::SOLID_COLOR_1;
	params.bar_width = defaults::linear_width;
	params.bar_height = defaults::linear_height;
	params.bar_min_height = defaults::linear_min_height;
	params.bar_space = defaults::linear_space;
	params.detail = defaults::linear_detail;
	params.falloff_weight = defaults::falloff_weight;
	params.gravity = defaults::gravity;
	params.stereo = false;
	params.rounded_corners = false;
	params.smoothing = smooting_mode::SM_NONE;
	vm_params[visual_mode::VM_LINEAR_BARS] = params;

	params.bar_mode = bar_mode::BM_GRADIENT;
	params.gradient_mode = gradient_color::GRADIENT_COLOR_0;
	params.bar_width = defaults::gradient_width;
	params.bar_height = defaults::gradient_height;
	params.bar_min_height = defaults::gradient_min_height;
	params.bar_space = defaults::gradient_space;
	params.detail = defaults::gradient_detail;
	params.falloff_weight = defaults::falloff_weight;
	params.gravity = defaults::gravity;
	params.stereo = false;
	params.rounded_corners = false;
	params.smoothing = smooting_mode::SM_NONE;
	vm_params[visual_mode::VM_GRADIENT_BARS] = params;
}

void visualizer_source::init_params()
{
	fill_default_params(config.vm_params);
}

visual_params default_params_for(visual_mode vm)
{
	std::map<visual_mode, visual_params> m;
	fill_default_params(m);
	return m[vm];
}

static float getRadiusData(uint16_t bar_width)
{
	return static_cast<float>(bar_width / 2);
}

void visualizer_source::update(obs_data_t *settings)
{
	// Serialize the whole reconfiguration against tick()/render() on the graphics thread; the block
	// below resets the visualizer and reallocates config.buffer that they read (see m_render_mutex).
	std::lock_guard<std::mutex> lock(m_render_mutex);

	visual_mode old_mode = config.visual;

	config.audio_source_name = obs_data_get_string(settings, S_AUDIO_SOURCE);
	config.sample_rate = (uint32_t)obs_data_get_int(settings, S_SAMPLE_RATE);
	config.sample_size = config.sample_rate / config.fps;
	config.visual = (visual_mode)(obs_data_get_int(settings, S_TEMPLATE_LIST));

	visual_params params;

	params.stereo = obs_data_get_bool(settings, S_STEREO);
	params.stereo_space = (uint16_t)obs_data_get_int(settings, S_STEREO_SPACE);
	params.bar_width = (uint16_t)obs_data_get_int(settings, S_BAR_WIDTH);
	params.bar_space = (uint16_t)obs_data_get_int(settings, S_BAR_SPACE);
	params.detail = (uint16_t)obs_data_get_int(settings, S_DETAIL);
	params.bar_height = (uint16_t)obs_data_get_int(settings, S_BAR_HEIGHT);
	params.radius = 0.0;

	params.smoothing = (smooting_mode)obs_data_get_int(settings, "custom_font");

	params.use_auto_scale = obs_data_get_bool(settings, S_AUTO_SCALE);
	params.scale_size = obs_data_get_double(settings, S_SCALE_SIZE);
	params.scale_boost = obs_data_get_double(settings, S_SCALE_BOOST);

	params.sgs_passes = (uint32_t)obs_data_get_int(settings, S_SGS_PASSES);
	params.sgs_points = (uint32_t)obs_data_get_int(settings, S_SGS_POINTS);
	params.falloff_weight = obs_data_get_double(settings, S_FALLOFF);
	params.gravity = obs_data_get_double(settings, S_GRAVITY);
	params.mcat_smoothing_factor = obs_data_get_double(settings, S_FILTER_STRENGTH);
	config.draw_cx = UTIL_MAX(params.detail * (params.bar_width + params.bar_space) - params.bar_space, 10);
	config.draw_cy = UTIL_MAX(params.bar_height + (params.stereo ? params.stereo_space : 0), 10);
	config.cx = config.draw_cx + MARGIN * 2;
	config.cy = config.draw_cy + MARGIN * 2;
	config.margin = MARGIN;

	params.gradient_mode = (gradient_color)obs_data_get_int(settings, S_GRADIENT_COLOR);
	params.solid_mode = (solid_color)obs_data_get_int(settings, S_SOLID_COLOR);
	switch (config.visual) {
	case visual_mode::VM_BASIC_BARS:
		params.bar_mode = bar_mode::BM_BASIC;
		params.color = (uint32_t)obs_data_get_int(settings, S_COLOR);
		break;
	case visual_mode::VM_FILLET_BARS:
		params.bar_mode = bar_mode::BM_FILLET;
		params.smoothing = smooting_mode::SM_SGS;
		params.sgs_points = defaults::sgs_points;
		params.sgs_passes = defaults::sgs_passes;
		params.color = (uint32_t)obs_data_get_int(settings, S_COLOR);
		params.bar_min_height = params.bar_width;
		params.radius = getRadiusData(params.bar_width);
		params.rounded_corners = true;
		break;
	case visual_mode::VM_LINEAR_BARS:
		params.bar_mode = bar_mode::BM_LINEAR;
		params.color = (uint32_t)PLSVisualizerResource::Instance()->getSolidColor(params.solid_mode);
		break;
	case visual_mode::VM_GRADIENT_BARS:
		params.bar_mode = bar_mode::BM_GRADIENT;
		break;
	default:
		break;
	}

	config.vm_params[config.visual] = params;
	if (config.visual == visual_mode::VM_GRADIENT_BARS)
		PLSVisualizerResource::Instance()->ensureGradientTextureLoaded(params.gradient_mode);

	if (visualizer) /* this modifies sample size, if an internal audio source is used */
		visualizer->update();

	if (old_mode != config.visual || !visualizer) {
		if (visualizer) {
			visualizer.reset();
		}

		if (config.buffer)
			bfree(config.buffer);
		config.buffer = static_cast<pcm_stereo_sample *>(bzalloc(config.sample_size * sizeof(pcm_stereo_sample)));

		switch (config.visual) {
		case visual_mode::VM_BASIC_BARS:
		case visual_mode::VM_FILLET_BARS:
		case visual_mode::VM_LINEAR_BARS:
		case visual_mode::VM_GRADIENT_BARS:
			visualizer = std::make_unique<bar_visualizer>(&config);
			break;
		default:
			break;
		}
	}
}

void visualizer_source::tick(float seconds) const
{
	if (!obs_source_showing(config.source))
		return;

	std::lock_guard<std::mutex> lock(m_render_mutex);
	if (visualizer)
		visualizer->tick(seconds);

	if (visualizer) {
		visualizer->render();
	}
}

void visualizer_source::render(gs_effect_t *effect_)
{
	std::lock_guard<std::mutex> lock(m_render_mutex);
	if (!visualizer)
		return;

	config.render_texture = visualizer->get_texture();
	if (!config.render_texture) {
		return;
	}

	if (config.render_texture) {

		const bool srgb = gs_get_color_space() == GS_CS_SRGB;
		const bool previous = gs_framebuffer_srgb_enabled();
		gs_enable_framebuffer_srgb(!srgb);

		gs_blend_state_push();
		gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);

		gs_eparam_t *const param = gs_effect_get_param_by_name(effect_, "image");
		if (srgb)
			gs_effect_set_texture(param, config.render_texture);
		else
			gs_effect_set_texture_srgb(param, config.render_texture);

		gs_draw_sprite(config.render_texture, 0, 0, 0);

		gs_blend_state_pop();
		gs_enable_framebuffer_srgb(previous);
	}
}

// OBS property panel is now a single button that opens
// the custom PLSSourcePropertyDialog subclass on the UI thread (mirrors text-template).
static bool open_properties_clicked(obs_properties_t *props, obs_property_t *property, void *data)
{
	pls_unused(props, property);
	auto *vs = static_cast<visualizer_source *>(data);
	if (!vs)
		return false;

	// Hold a strong ref across the async hop: the source could be deleted between this click and the
	// UI-thread callback, which would leave openForSource() with a dangling pointer. obs_source_get_ref
	// returns null if the source is already being destroyed.
	obs_source_t *source = obs_source_get_ref(vs->get_source());
	if (!source)
		return false;
	pls_async_call_mt([source]() {
		PLSSourcePropertyDialog::openForSource(source);
		obs_source_release(source);
	});
	return false;
}

static obs_properties_t *get_properties(void *data)
{
	obs_properties_t *props = obs_properties_create();
	obs_properties_add_button2(props, "open_properties", T_SOURCE, open_properties_clicked, data);
	return props;
}

void register_audio_visualizer_source()
{
	obs_source_info si = {};
	si.id = "prism_audio_visualizer_source";
	si.type = OBS_SOURCE_TYPE_INPUT;
	si.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_SRGB;
	si.get_properties = get_properties;
	si.get_dark_icon = [](void *) -> const char * { return obs_module_file("resources/images/Dark/spectralizer_dark.svg"); };
	si.get_light_icon = [](void *) -> const char * { return obs_module_file("resources/images/Light/spectralizer_light.svg"); };
	si.icon_type = OBS_ICON_TYPE_CUSTOM;

	si.get_name = [](void *) { return T_SOURCE; };
	si.create = [](obs_data_t *settings, obs_source_t *source) { return static_cast<void *>(pls_new<visualizer_source>(source, settings)); };
	si.destroy = [](void *data) {
		static_cast<visualizer_source *>(data)->destroy();
		pls_delete(static_cast<visualizer_source *>(data));
	};
	si.get_width = [](void *data) { return static_cast<visualizer_source *>(data)->get_width(); };
	si.get_height = [](void *data) { return static_cast<visualizer_source *>(data)->get_height(); };

	si.get_defaults = [](obs_data_t *settings) {
		obs_data_set_default_int(settings, S_COLOR, 0xFFFFFFFF);
		obs_data_set_default_int(settings, S_DETAIL, defaults::basic_detail);
		obs_data_set_default_bool(settings, S_STEREO, defaults::stereo);
		obs_data_set_default_int(settings, S_TAB, 0);
		obs_data_set_default_int(settings, S_TEMPLATE_LIST, (int)visual_mode::VM_BASIC_BARS);
		obs_data_set_default_int(settings, S_SAMPLE_RATE, defaults::sample_rate);
		obs_data_set_default_int(settings, S_FILTER_MODE, (int)smooting_mode::SM_NONE);
		obs_data_set_default_double(settings, S_FILTER_STRENGTH, defaults::mcat_smooth);
		obs_data_set_default_double(settings, S_GRAVITY, defaults::gravity);
		obs_data_set_default_double(settings, S_FALLOFF, defaults::falloff_weight);
		obs_data_set_default_int(settings, S_SGS_PASSES, defaults::sgs_passes);
		obs_data_set_default_int(settings, S_SGS_POINTS, defaults::sgs_points);
		obs_data_set_default_int(settings, S_BAR_WIDTH, defaults::basic_width);
		obs_data_set_default_int(settings, S_BAR_HEIGHT, defaults::basic_height);
		obs_data_set_default_int(settings, S_BAR_SPACE, defaults::basic_space);
		obs_data_set_default_bool(settings, S_AUTO_SCALE, defaults::use_auto_scale);
		obs_data_set_default_double(settings, S_SCALE_SIZE, defaults::scale_size);
		obs_data_set_default_double(settings, S_SCALE_BOOST, defaults::scale_boost);
		// Seed the remaining keys update() reads, so "restore defaults" / older projects do not fall
		// back to raw obs zero. Without S_SOLID_COLOR the Linear template read 0 (white) instead of
		// its intended first colour. "custom_font" is the (legacy-named) smoothing key read in update().
		obs_data_set_default_string(settings, S_AUDIO_SOURCE, defaults::audio_source);
		obs_data_set_default_int(settings, S_STEREO_SPACE, 0);
		obs_data_set_default_int(settings, S_SOLID_COLOR, (int)solid_color::SOLID_COLOR_1);
		obs_data_set_default_int(settings, S_GRADIENT_COLOR, (int)gradient_color::GRADIENT_COLOR_0);
		obs_data_set_default_int(settings, "custom_font", (int)smooting_mode::SM_NONE);
	};

	si.update = [](void *data, obs_data_t *settings) { static_cast<visualizer_source *>(data)->update(settings); };
	si.video_tick = [](void *data, float seconds) { static_cast<visualizer_source *>(data)->tick(seconds); };
	si.video_render = [](void *data, gs_effect_t *effect) {
		auto visualizer = static_cast<visualizer_source *>(data);
		if (visualizer)
			visualizer->render(effect);
	};
	si.type_data = PLSVisualizerResource::Instance();
	si.free_type_data = [](void *type_data) { static_cast<PLSVisualizerResource *>(type_data)->freeVisualizerResource(); };

	obs_register_source(&si);
}

void register_audio_visualizer_properties_factory()
{
	PLSSourcePropertyDialog::registerFactory(
		QStringLiteral("prism_audio_visualizer_source"),
		[](obs_source_t *s) -> PLSSourcePropertyDialog * { return new AudioVisualizerPropertiesDialog(s, static_cast<QWidget *>(obs_frontend_get_main_window())); },
		pls::SideBarButtonIndex::AudioVisualizer);
}
