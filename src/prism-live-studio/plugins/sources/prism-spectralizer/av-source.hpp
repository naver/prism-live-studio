/**
 * This file is part of spectralizer
 * which is licensed under the GPL v2.0
 * See LICENSE or http://www.gnu.org/licenses
 * github.com/univrsal/spectralizer
 */
#pragma once

#include "av-util.hpp"
#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include <fftw3.h>
#include <thread>

class audio_visualizer;

using fftw_plan_dft_r2c_1d_func = fftw_plan (*)(int n, double *in, fftw_complex *out, unsigned int flags);
using fftw_destroy_plan_func = void (*)(fftw_plan p);
using fftw_execute_func = void (*)(fftw_plan p);

struct visual_params {
	smooting_mode smoothing = smooting_mode::SM_NONE;
	uint32_t color = defaults::basic_color;
	uint16_t detail = defaults::basic_detail;

	/* smoothing */
	uint32_t sgs_points = defaults::sgs_points;
	uint32_t sgs_passes = defaults::sgs_passes;

	/* scaling */
	bool use_auto_scale = defaults::use_auto_scale;
	double scale_boost = defaults::scale_boost;
	double scale_size = defaults::scale_size;

	double mcat_smoothing_factor = defaults::mcat_smooth;

	/* Bar visualizer settings */
	enum bar_mode bar_mode = bar_mode::BM_BASIC;
	uint16_t bar_space = defaults::basic_space;
	uint16_t bar_width = defaults::basic_width;
	uint16_t bar_height = defaults::basic_height;
	uint16_t bar_min_height = defaults::basic_min_height;
	float radius = 0.0;

	bool rounded_corners = false;
	float corner_radius = 0.5f;
	uint16_t corner_points = 10;

	/* General spectrum settings */
	bool stereo = defaults::stereo;
	uint16_t stereo_space = 0;
	double falloff_weight = defaults::falloff_weight;
	double gravity = defaults::gravity;

	/* Color settings */
	enum solid_color solid_mode = solid_color::SOLID_COLOR_1;
	enum gradient_color gradient_mode = gradient_color::GRADIENT_COLOR_0;
};

struct config {
	std::mutex value_mutex;

	/* obs source stuff */
	obs_source_t *source{};
	obs_data_t *settings{};

	std::string capture_name{};
	obs_weak_source_t *capture_source{};

	gs_texture_t *render_texture{};

	std::string audio_source_name = "";
	uint16_t fps = defaults::fps;

	/* Audio settings */
	uint32_t sample_rate = defaults::sample_rate;
	uint32_t sample_size = defaults::sample_size;

	double low_cutoff_freq = defaults::lfreq_cut;
	double high_cutoff_freq = defaults::hfreq_cut;

	uint16_t cx = defaults::cx;
	uint16_t cy = defaults::cy;
	uint16_t draw_cx = defaults::cx;
	uint16_t draw_cy = defaults::cy;
	uint16_t margin = defaults::margin;

	/* Misc */
	bool auto_clear = false;
	bool read_data = false; /* Audio source will return false if reading failed */
	pcm_stereo_sample *buffer = nullptr;

	/* Appearance settings */
	visual_mode visual = visual_mode::VM_BASIC_BARS;

	std::map<visual_mode, visual_params> vm_params{};
};

enum class source_event_type { SET_CREATE = 1, SET_DESTROY, SET_RENAME };

struct changed_source_info {
	source_event_type type;
	std::string prev_name;
	std::string cur_name;
};

class PLSVisualizerResource {
protected:
	PLSVisualizerResource();
	virtual ~PLSVisualizerResource();

public:
	static PLSVisualizerResource *Instance()
	{
		static PLSVisualizerResource resource;
		return &resource;
	};

	gs_texture_t *getGradientTexture(gradient_color mode) { return gradient_texture[mode].load(); }
	long long getSolidColor(solid_color mode) { return solid_rgb[mode]; }
	std::vector<std::string> getAudioSources() const { return audio_sources; }
	void setAudioSources(std::vector<std::string> vec)
	{
		audio_sources.clear();
		audio_sources.swap(vec);
	}

	void ensureGradientTextureLoaded(gradient_color mode);
	void registerVisualizerInstance();
	void unregisterVisualizerInstance();
	void freeVisualizerResource();

private:
	enum class GradientLoadState { Unloaded, Loading, Ready, Stopping };

	static void source_changed(void *data, calldata_t *calldata);

	std::map<solid_color, long long> solid_rgb{};
	std::map<gradient_color, std::atomic<gs_texture_t *>> gradient_texture{};
	std::vector<std::string> audio_sources{};

	source_event_type create_type = source_event_type::SET_CREATE;
	source_event_type destroy_type = source_event_type::SET_DESTROY;
	source_event_type rename_type = source_event_type::SET_RENAME;

	std::mutex gradient_mutex;
	std::condition_variable gradient_cv;
	bool gradient_releasing = false;
	uint32_t visualizer_instance_count = 0;
	std::map<gradient_color, GradientLoadState> gradient_load_state{};
	std::map<gradient_color, std::thread> gradient_threads{};

	void releaseGradientTextures(bool finalRelease);
};

/* Per-template default visual_params (bar mode, sizes, smoothing, stereo, colors).
 * Shared by visualizer_source::init_params() and the properties dialog's template-switch
 * re-seed logic, so both stay in sync without the dialog needing a visualizer_source instance. */
visual_params default_params_for(visual_mode vm);

// Audio-source candidates, shared with the properties dialog so the
// picker and the default pick are computed from one enumeration (see av-source.cpp for the predicates
// and for why they reproduce v5.1.3 rather than the current mixer's order).
//
// audioSourcePickerNames(): everything the picker may list — audio-active INPUT sources, self excluded,
// ascending byte order. Global devices are included; they are ordinary non-private INPUT sources.
std::vector<std::string> audioSourcePickerNames(const obs_source_t *self);
// defaultAudioSourceName(): the name a newly added source is seeded with — the same candidates narrowed
// to those the v5.1.3 Audio Mixer would have shown (active in the program, not hidden in the mixer),
// first by locale-aware name order. Empty when nothing qualifies, which means "No Source".
std::string defaultAudioSourceName(const obs_source_t *self);
// The seeded name is remembered on the source (private settings, S_DEFAULT_AUDIO_SOURCE) because
// "Defaults" restores *that* name instead of re-picking a device — v5.1.3's set_default_audio_source /
// default_properties pair.
void rememberDefaultAudioSourceName(obs_source_t *source, const std::string &name);
std::string rememberedDefaultAudioSourceName(obs_source_t *source);
// Whether a remembered name still refers to an existing audio-capable source. Deliberately weaker than
// audioSourcePickerNames() membership: "Defaults" must restore a paused or momentarily silent source
// instead of forgetting it. Not callable from inside an obs_enum_sources callback (see the definition).
bool audioSourceExistsByName(const std::string &name, const obs_source_t *self);

class visualizer_source {
	config config;
	std::unique_ptr<audio_visualizer> visualizer{nullptr};
	// OBS_SOURCE_VIDEO defers update callbacks to video tick, so update/tick/render currently run
	// serially on the video/render thread and do not form a cross-thread ABBA lock cycle. Construction
	// calls update() before the source is published, and destruction runs after source references drain.
	// Keep this lock around the visualizer+buffer lifecycle in case those call paths change.
	mutable std::mutex m_render_mutex;

public:
	visualizer_source(obs_source_t *source, obs_data_t *settings);
	~visualizer_source() = default;

	void destroy();
	void init_params();
	void update(obs_data_t *settings);
	void tick(float seconds) const;
	void render(gs_effect_t *effect);
	uint32_t get_width() const { return config.cx; }
	uint32_t get_height() const { return config.cy; }
	obs_source_t *get_source() const { return config.source; }
};
