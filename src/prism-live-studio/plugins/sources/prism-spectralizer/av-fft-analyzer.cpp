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

#include "av-fft-analyzer.hpp"
#include "av-audio-reader.hpp"
#include <algorithm>
#include <cmath>
#include <liblog.h>
#include <numeric>

using namespace std;

spectrum_visualizer::spectrum_visualizer(config *cfg) : audio_visualizer(cfg), m_cfg(cfg)
{
	update();
}

spectrum_visualizer::~spectrum_visualizer()
{
	destroy_fft_resources();
}

void spectrum_visualizer::destroy_fft_resources()
{
	//  GPU/CPU perf: FFT plans are cached (created on buffer
	// realloc, reused each frame) instead of created+destroyed per frame. Destroy them before
	// freeing the buffers they reference.
	if (m_fftw_plan_left)
		fftw_destroy_plan(m_fftw_plan_left);
	if (m_fftw_plan_right)
		fftw_destroy_plan(m_fftw_plan_right);
	m_fftw_plan_left = nullptr;
	m_fftw_plan_right = nullptr;
	bfree(m_fftw_input_left);
	bfree(m_fftw_input_right);
	bfree(m_fftw_output_left);
	bfree(m_fftw_output_right);
	m_fftw_input_left = nullptr;
	m_fftw_input_right = nullptr;
	m_fftw_output_left = nullptr;
	m_fftw_output_right = nullptr;
	m_fftw_results = 0;
	m_fft_ready = false;
}

void spectrum_visualizer::update()
{
	audio_visualizer::update();
	m_monstercat_smoothing_weights.clear(); /* Force recomputing of smoothing */
	m_previous_max_heights.clear();         /* clear old values */

	if (m_cfg->sample_size != m_last_sample_size || !m_fft_ready) {
		m_fft_ready = false;
		const size_t fftw_results = (size_t)m_cfg->sample_size / 2 + 1;
		double *fftw_input_left = (double *)bmalloc(sizeof(double) * m_cfg->sample_size);
		double *fftw_input_right = (double *)bmalloc(sizeof(double) * m_cfg->sample_size);
		fftw_complex *fftw_output_left = (fftw_complex *)bmalloc(sizeof(fftw_complex) * fftw_results);
		fftw_complex *fftw_output_right = (fftw_complex *)bmalloc(sizeof(fftw_complex) * fftw_results);

		if (!fftw_input_left || !fftw_input_right || !fftw_output_left || !fftw_output_right) {
			PLS_ERROR("prism-spectralizer", "Failed to allocate FFT buffers for sample size %u", m_cfg->sample_size);
			bfree(fftw_input_left);
			bfree(fftw_input_right);
			bfree(fftw_output_left);
			bfree(fftw_output_right);
			return;
		}

		// perf: (re)create the cached FFT plans bound to the
		// freshly allocated buffers. FFTW_ESTIMATE planning does not touch the input arrays, so
		// each frame can just fftw_execute() the cached plan — bit-identical to the original per-frame
		// plan, minus the per-frame create/destroy cost. Both L and R buffers always exist here, so
		// both plans are built regardless of the current stereo setting.
		fftw_plan fftw_plan_left = fftw_plan_dft_r2c_1d(static_cast<int>(m_cfg->sample_size), fftw_input_left, fftw_output_left, FFTW_ESTIMATE);
		fftw_plan fftw_plan_right = fftw_plan_dft_r2c_1d(static_cast<int>(m_cfg->sample_size), fftw_input_right, fftw_output_right, FFTW_ESTIMATE);
		if (!fftw_plan_left || !fftw_plan_right) {
			PLS_ERROR("prism-spectralizer", "Failed to create FFT plans for sample size %u", m_cfg->sample_size);
			if (fftw_plan_left)
				fftw_destroy_plan(fftw_plan_left);
			if (fftw_plan_right)
				fftw_destroy_plan(fftw_plan_right);
			bfree(fftw_input_left);
			bfree(fftw_input_right);
			bfree(fftw_output_left);
			bfree(fftw_output_right);
			return;
		}

		destroy_fft_resources();
		m_fftw_results = fftw_results;
		m_fftw_input_left = fftw_input_left;
		m_fftw_input_right = fftw_input_right;
		m_fftw_output_left = fftw_output_left;
		m_fftw_output_right = fftw_output_right;
		m_fftw_plan_left = fftw_plan_left;
		m_fftw_plan_right = fftw_plan_right;
		m_last_sample_size = m_cfg->sample_size;
		m_fft_ready = true;
	}
	visual_params params = m_cfg->vm_params[m_cfg->visual];
	if (params.rounded_corners) {
		m_circle_points.clear();
		m_corner_radius = params.radius;
		struct vec2 offset = {};
		float angle = 180;
		for (int i = 0, l = 4 * params.corner_points; i <= l; i++) {
			offset.x = sin(RAD(angle)) * m_corner_radius;
			offset.y = cos(RAD(angle)) * m_corner_radius;

			m_circle_points.emplace_back(offset);
			angle += 360 / l;
		}
	}
}

bool spectrum_visualizer::assign_bars_data(float seconds)
{
	visual_params params = m_cfg->vm_params[m_cfg->visual];
	if (m_sleeping) {
		m_sleep_count += seconds;
		if (m_sleep_count >= 0.25f) {
			m_sleeping = false;
			m_sleep_count = 0.f;
		}
		m_bars_left.assign(params.detail + DEAD_BAR_OFFSET, 0.0);
		m_bars_right.assign(params.detail + DEAD_BAR_OFFSET, 0.0);
		return false;
	}

	audio_visualizer::tick(seconds);

	if (!m_cfg->read_data) {
		m_bars_left.assign(params.detail + DEAD_BAR_OFFSET, 0.0);
		m_bars_right.assign(params.detail + DEAD_BAR_OFFSET, 0.0);
		return false;
	}
	if (!m_fft_ready)
		return false;
	return true;
}

void spectrum_visualizer::tick(float seconds)
{
	if (!assign_bars_data(seconds))
		return;
	if (!m_fft_ready || !m_fftw_input_left || !m_fftw_input_right || !m_fftw_output_left || !m_fftw_output_right ||
	    !m_fftw_plan_left || !m_fftw_plan_right)
		return;

	visual_params params = m_cfg->vm_params[m_cfg->visual];
	const auto win_height = params.bar_height;
	bool is_silent_left = true;
	bool is_silent_right = true;

	if (params.stereo) {
		is_silent_left = prepare_fft_input(m_cfg->buffer, m_cfg->sample_size, m_fftw_input_left, channel_mode::CM_LEFT);
		is_silent_right = prepare_fft_input(m_cfg->buffer, m_cfg->sample_size, m_fftw_input_right, channel_mode::CM_RIGHT);
	} else {
		is_silent_left = prepare_fft_input(m_cfg->buffer, m_cfg->sample_size, m_fftw_input_left, channel_mode::CM_LEFT);
	}

	if (!(is_silent_left && is_silent_right)) {
		m_silent_runs = 0;
	} else {
		++m_silent_runs;
	}

	/* to do make this a constant */
	if (m_silent_runs < 30) {
		auto height = win_height;
		double grav = 1 - (params.gravity / 100);
		// Cached plans (created in update() on buffer realloc) — just execute, no per-frame create/destroy.
		if (!m_fftw_plan_left)
			return;
		if (params.stereo) {
			if (!m_fftw_plan_right)
				return;
			fftw_execute_dft_r2c(m_fftw_plan_right, m_fftw_input_right, m_fftw_output_right);
			height /= 2;
		}

		fftw_execute_dft_r2c(m_fftw_plan_left, m_fftw_input_left, m_fftw_output_left);

		create_spectrum_bars(m_fftw_output_left, m_fftw_results, height, params.detail + DEAD_BAR_OFFSET, &m_bars_left_new, &m_bars_falloff_left);
		if (params.stereo) {
			create_spectrum_bars(m_fftw_output_right, m_fftw_results, height, params.detail + DEAD_BAR_OFFSET, &m_bars_right_new, &m_bars_falloff_right);

			m_bars_right.resize(m_bars_right_new.size(), 0.0);
			for (size_t i = 0; i < m_bars_right.size(); i++) {
				m_bars_right[i] = m_bars_right[i] * (params.gravity / 100) + m_bars_right_new[i] * grav;
			}
		}

		m_bars_left.resize(m_bars_left_new.size(), 0.0);
		for (size_t i = 0; i < m_bars_left.size(); i++) {
			m_bars_left[i] = m_bars_left[i] * (params.gravity / 100) + m_bars_left_new[i] * grav;
		}

		// Plans are cached; no per-frame destroy (see update()/dtor).
		return;
	} else {
		m_sleeping = true;
		m_bars_left.assign(params.detail + DEAD_BAR_OFFSET, 0.0);
		m_bars_right.assign(params.detail + DEAD_BAR_OFFSET, 0.0);
		return;
	}
}

void spectrum_visualizer::destroy_rounded_rect_vb_cache()
{
	for (auto &e : m_rounded_rect_vb_cache) {
		if (e.second)
			gs_vertexbuffer_destroy(e.second);
	}
	m_rounded_rect_vb_cache.clear();
}

void spectrum_visualizer::sync_rounded_rectangle_vb_cache_for_render(bool rounded_corners, uint32_t corner_points, float radius, uint32_t bar_width)
{
	/* Must match everything that affects build_rounded_rectangle_vb() besides per-bar height. */
	if (rounded_corners) {
		if (corner_points != m_rounded_rect_cache_key_cp || radius != m_rounded_rect_cache_key_radius || bar_width != m_rounded_rect_cache_key_bw) {
			destroy_rounded_rect_vb_cache();
			m_rounded_rect_cache_key_cp = corner_points;
			m_rounded_rect_cache_key_radius = radius;
			m_rounded_rect_cache_key_bw = bar_width;
		}
	} else {
		if (!m_rounded_rect_vb_cache.empty()) {
			destroy_rounded_rect_vb_cache();
			m_rounded_rect_cache_key_cp = UINT32_MAX;
			m_rounded_rect_cache_key_radius = -1.f;
			m_rounded_rect_cache_key_bw = UINT32_MAX;
		}
	}
}

gs_vertbuffer_t *spectrum_visualizer::build_rounded_rectangle_vb(uint32_t height_px)
{
	visual_params params = m_cfg->vm_params[m_cfg->visual];
	const float height = (float)height_px;

	gs_render_start(true);

	// Top right
	for (int i = 0; i < params.corner_points; i++) {
		auto &v = m_circle_points[i];
		auto &v1 = m_circle_points[i + 1];
		gs_vertex2f(v.x, v.y);
		gs_vertex2f(v1.x, v1.y);
		gs_vertex2f(0.5f, 0.5f);
	}

	auto diameter = params.bar_width;
	// bottom right
	for (int i = 10; i < params.corner_points * 2; i++) {
		auto &v = m_circle_points[i];
		auto &v1 = m_circle_points[i + 1];
		gs_vertex2f(v.x, v.y + height - diameter);
		gs_vertex2f(v1.x, v1.y + height - diameter);
		gs_vertex2f(0.5f, 0.5f);
	}

	auto offset = (params.bar_width % 2 == 0) ? 0 : 1;
	if (offset) {
		gs_vertex2f(0.0, -params.radius);
		gs_vertex2f(0.0, height - params.radius - (float)offset);
		gs_vertex2f((float)offset, height - params.radius - (float)offset);

		gs_vertex2f(0.0, -params.radius);
		gs_vertex2f((float)offset, height - params.radius - (float)offset);
		gs_vertex2f((float)offset, -params.radius);
	}

	// bottom left
	for (int i = 20; i < params.corner_points * 3; i++) {
		auto &v = m_circle_points[i];
		auto &v1 = m_circle_points[i + 1];
		gs_vertex2f(v.x + (float)offset, v.y + height - diameter);
		gs_vertex2f(v1.x + (float)offset, v1.y + height - diameter);
		gs_vertex2f(0.5f, 0.5f);
	}

	// top left
	for (int i = 30; i < params.corner_points * 4; i++) {
		auto &v = m_circle_points[i];
		auto &v1 = m_circle_points[i + 1];
		gs_vertex2f(v.x + (float)offset, v.y);
		gs_vertex2f(v1.x + (float)offset, v1.y);
		gs_vertex2f(0.5f, 0.5f);
	}

	return gs_render_save();
}

gs_vertbuffer_t *spectrum_visualizer::make_rounded_rectangle(float height, bool circle)
{
	UNUSED_PARAMETER(circle);
	const uint32_t h = (uint32_t)lrintf(fmaxf(0.f, height));

	/*
	 * Key = bar height in pixels: mesh only scales vertically via y += height - diameter;
	 * top cap uses fixed m_circle_points. Same (cp,radius,bar_width) + same h ⇒ identical vertices.
	 */
	auto found = m_rounded_rect_vb_cache.find(h);
	if (found != m_rounded_rect_vb_cache.end())
		return found->second;

	gs_vertbuffer_t *vb = build_rounded_rectangle_vb(h);
	if (vb)
		m_rounded_rect_vb_cache[h] = vb;
	return vb;
}

bool spectrum_visualizer::prepare_fft_input(const pcm_stereo_sample *buffer, uint32_t sample_size, double *fftw_input, channel_mode channel_mode) const
{
	bool is_silent = true;

	for (auto i = 0u; i < sample_size; ++i) {
		switch (channel_mode) {
		case channel_mode::CM_LEFT:
			fftw_input[i] = buffer[i].l;
			break;
		case channel_mode::CM_RIGHT:
			fftw_input[i] = buffer[i].r;
			break;
		case channel_mode::CM_BOTH:
			fftw_input[i] = buffer[i].l + buffer[i].r;
			break;
		default:
			break;
		}

		if (is_silent && fftw_input[i] > 0)
			is_silent = false;
	}

	return is_silent;
}

void spectrum_visualizer::smooth_bars(doublev *bars)
{
	visual_params params = m_cfg->vm_params[m_cfg->visual];
	switch (params.smoothing) {
	case smooting_mode::SM_MONSTERCAT:
		monstercat_smoothing(bars);
		break;
	case smooting_mode::SM_SGS:
		sgs_smoothing(bars);
		break;
	default:;
	}
}

void spectrum_visualizer::sgs_smoothing(doublev *bars)
{
	auto original_bars = *bars;

	visual_params params = m_cfg->vm_params[m_cfg->visual];
	auto smoothing_passes = params.sgs_passes;
	auto smoothing_points = params.sgs_points;

	for (auto pass = 0u; pass < smoothing_passes; ++pass) {
		auto pivot = static_cast<uint32_t>(std::floor(smoothing_points / 2.0));

		for (auto i = 0u; i < pivot; ++i) {
			(*bars)[i] = original_bars[i];
			(*bars)[original_bars.size() - i - 1] = original_bars[original_bars.size() - i - 1];
		}

		auto smoothing_constant = 1.0 / (2.0 * pivot + 1.0);
		for (auto i = pivot; i < (original_bars.size() - pivot); ++i) {
			auto sum = 0.0;
			for (auto j = 0u; j <= (2 * pivot); ++j) {
				sum += (smoothing_constant * original_bars[i + j - pivot]) + j - pivot;
			}
			(*bars)[i] = sum;
		}

		// prepare for next pass
		if (pass < (smoothing_passes - 1)) {
			original_bars = *bars;
		}
	}
}

void spectrum_visualizer::monstercat_smoothing(doublev *bars)
{
	auto bars_length = static_cast<int64_t>(bars->size());

	// re-compute weights if needed, this is a performance tweak to computer the
	// smoothing considerably faster
	if (m_monstercat_smoothing_weights.size() != bars->size()) {
		m_monstercat_smoothing_weights.resize(bars->size());
		for (auto i = 0u; i < bars->size(); ++i) {
			visual_params params = m_cfg->vm_params[m_cfg->visual];
			m_monstercat_smoothing_weights[i] = std::pow(params.mcat_smoothing_factor, i);
		}
	}

	// apply monstercat sytle smoothing
	// Since this type of smoothing smoothes the bars around it, doesn't make
	// sense to smooth the first value so skip it.
	for (auto i = 1L; i < bars_length; ++i) {
		auto outer_index = static_cast<size_t>(i);

		visual_params params = m_cfg->vm_params[m_cfg->visual];
		if ((*bars)[outer_index] < params.bar_min_height) {
			(*bars)[outer_index] = params.bar_min_height;
		} else {
			monstercat_calculate_weight(bars, i);
		}
	}
}

void spectrum_visualizer::monstercat_calculate_weight(doublev *bars, int index_)
{
	auto bars_length = static_cast<int64_t>(bars->size());
	auto outer_index = static_cast<size_t>(index_);

	for (int64_t j = 0; j < bars_length; ++j) {
		if (index_ != j) {
			const auto index = static_cast<size_t>(j);
			const auto weighted_value = (*bars)[outer_index] / m_monstercat_smoothing_weights[static_cast<size_t>(std::abs(index_ - j))];

			// Note: do not use max here, since it's actually slower.
			// Separating the assignment from the comparison avoids an
			// unneeded assignment when (*bars)[index] is the largest
			// which
			// is often
			if ((*bars)[index] < weighted_value)
				(*bars)[index] = weighted_value;
		}
	}
}

void spectrum_visualizer::apply_falloff(const doublev &bars, doublev *falloff_bars) const
{
	// Screen size has change which means previous falloff values are not valid
	if (falloff_bars->size() != bars.size()) {
		*falloff_bars = bars;
		return;
	}

	visual_params params = m_cfg->vm_params[m_cfg->visual];
	for (auto i = 0u; i < bars.size(); ++i) {
		// falloff should always by at least one
		auto falloff_value = min((*falloff_bars)[i] * (params.falloff_weight / 100), (*falloff_bars)[i] - 1);

		(*falloff_bars)[i] = max(falloff_value, bars[i]);
	}
}

void spectrum_visualizer::calculate_moving_average_and_std_dev(double new_value, size_t max_number_of_elements, doublev *old_values, double *moving_average, double *std_dev) const
{
	if (old_values->size() > max_number_of_elements)
		old_values->erase(old_values->begin());

	old_values->push_back(new_value);

	auto sum = std::accumulate(old_values->begin(), old_values->end(), 0.0);
	*moving_average = sum / (double)old_values->size();

	auto squared_summation = std::inner_product(old_values->begin(), old_values->end(), old_values->begin(), 0.0);
	*std_dev = std::sqrt((squared_summation / (double)old_values->size()) - std::pow(*moving_average, 2));
}

void spectrum_visualizer::scale_bars(int32_t height, doublev *bars)
{
	if (bars->empty())
		return;

	visual_params params = m_cfg->vm_params[m_cfg->visual];
	if (params.use_auto_scale) {
		const auto max_height_iter = std::max_element(bars->begin(), bars->end());

		// max number of elements to calculate for moving average
		const auto max_number_of_elements = static_cast<size_t>(((constants::auto_scale_span * m_cfg->sample_rate) / (static_cast<double>(m_cfg->sample_size))) * 2.0);

		double std_dev = 0.0;
		double moving_average = 0.0;
		calculate_moving_average_and_std_dev(*max_height_iter, max_number_of_elements, &m_previous_max_heights, &moving_average, &std_dev);

		maybe_reset_scaling_window(*max_height_iter, max_number_of_elements, &m_previous_max_heights, &moving_average, &std_dev);

		auto max_height = moving_average + (2 * std_dev);
		// avoid division by zero when
		// height is zero, this happens when
		// the sound is muted
		max_height = max(max_height, 1.0);

		for (double &bar : *bars) {
			bar = min(static_cast<double>(height - 1), ((bar / max_height) * height) - 1);
		}
	} else {
		for (double &bar : *bars) {
			bar *= params.scale_size;
			bar += params.scale_boost;
		}
	}
}

void spectrum_visualizer::maybe_reset_scaling_window(double current_max_height, size_t max_number_of_elements, doublev *values, double *moving_average, double *std_dev) const
{
	const auto reset_window_size = (constants::auto_scaling_reset_window * (double)max_number_of_elements);
	// Current max height is much larger than moving average, so throw away most
	// values re-calculate
	if (static_cast<double>(values->size()) > reset_window_size) {
		// get average over scaling window
		auto average_over_reset_window = std::accumulate(values->begin(), values->begin() + static_cast<int64_t>(reset_window_size), 0.0) / reset_window_size;

		// if short term average very different from long term moving average,
		// reset window and re-calculate
		if (std::abs(average_over_reset_window - *moving_average) > (constants::deviation_amount_to_reset * (*std_dev))) {
			values->erase(values->begin(), values->begin() + static_cast<int64_t>((static_cast<double>(values->size()) * constants::auto_scaling_erase_percent)));

			calculate_moving_average_and_std_dev(current_max_height, max_number_of_elements, values, moving_average, std_dev);
		}
	}
}

void spectrum_visualizer::create_spectrum_bars(fftw_complex *fftw_output, size_t fftw_results, int32_t win_height, uint32_t number_of_bars, doublev *bars, const doublev *bars_falloff)
{
	UNUSED_PARAMETER(bars_falloff);
	// cut off frequencies only have to be re-calculated if number of bars
	// change
	if (m_last_bar_count != number_of_bars) {
		recalculate_cutoff_frequencies(number_of_bars, &m_low_cutoff_frequencies, &m_high_cutoff_frequencies, &m_frequency_constants_per_bin);
		m_last_bar_count = number_of_bars;
	}

	// Separate the frequency spectrum into bars, the number of bars is based on
	// screen width
	generate_bars(number_of_bars, fftw_results, m_low_cutoff_frequencies, m_high_cutoff_frequencies, fftw_output, bars);

	// smoothing
	smooth_bars(bars);

	// scale bars
	scale_bars(win_height, bars);

	// falloff, save values for next falloff run
}

void spectrum_visualizer::recalculate_cutoff_frequencies(uint32_t number_of_bars, uint32v *low_cutoff_frequencies, uint32v *high_cutoff_frequencies, doublev *freqconst_per_bin) const
{
	auto freq_const = std::log10(m_cfg->low_cutoff_freq / m_cfg->high_cutoff_freq) / ((1.0 / (number_of_bars + 1.0)) - 1.0);

	(*low_cutoff_frequencies) = std::vector<uint32_t>(number_of_bars + 1);
	(*high_cutoff_frequencies) = std::vector<uint32_t>(number_of_bars + 1);
	(*freqconst_per_bin) = std::vector<double>(number_of_bars + 1);

	for (auto i = 0u; i <= number_of_bars; i++) {
		(*freqconst_per_bin)[i] = m_cfg->high_cutoff_freq * std::pow(10.0, (freq_const * -1) + (((i + 1.0) / (number_of_bars + 1.0)) * freq_const));

		auto frequency = (*freqconst_per_bin)[i] / (m_cfg->sample_rate / 2.0);

		(*low_cutoff_frequencies)[i] = static_cast<uint32_t>(std::floor(frequency * static_cast<double>(m_cfg->sample_size) / 4.0));

		if (i > 0) {
			if ((*low_cutoff_frequencies)[i] <= (*low_cutoff_frequencies)[i - 1]) {
				(*low_cutoff_frequencies)[i] = (*low_cutoff_frequencies)[i - 1] + 1;
			}
			(*high_cutoff_frequencies)[i - 1] = (*low_cutoff_frequencies)[i - 1];
		}
	}
}

void spectrum_visualizer::generate_bars(uint32_t number_of_bars, size_t fftw_results, const uint32v &low_cutoff_frequencies, const uint32v &high_cutoff_frequencies, const fftw_complex *fftw_output,
					doublev *bars) const
{
	if (bars->size() != number_of_bars) {
		bars->resize(number_of_bars, 0.0);
	}

	for (auto i = 0u; i < number_of_bars; i++) {
		double freq_magnitude = 0.0;
		for (auto cutoff_freq = low_cutoff_frequencies[i]; cutoff_freq <= high_cutoff_frequencies[i] && cutoff_freq < fftw_results; ++cutoff_freq) {
			freq_magnitude += std::sqrt((fftw_output[cutoff_freq][0] * fftw_output[cutoff_freq][0]) + (fftw_output[cutoff_freq][1] * fftw_output[cutoff_freq][1]));
		}
		(*bars)[i] = freq_magnitude / (high_cutoff_frequencies[i] - low_cutoff_frequencies[i] + 1);

		/* boost high freqs */
		(*bars)[i] *= (std::log2(2 + i) * (100.f / (float)number_of_bars));
		(*bars)[i] = std::pow((*bars)[i], 0.5);
	}
}
