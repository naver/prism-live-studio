/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

// Which child source feeds the published texture on a given tick. Kept free of OBS/Qt (every
// input is injected) so the branch the source takes can be reasoned about and exercised without
// a source instance, a graphics context or a media file.
//
// The rule it encodes: while a freshly swapped-in video child has not passed the render gate,
// present NOTHING and leave the previously published frame on screen. Feeding the image child
// during that window is what  reported -- the switching logic is group-agnostic,
// but the asset behind image_file_path is not: remote items resolve to a full-resolution
// background_static (a still of that very video, so the gap is invisible) while MY motion
// imports resolve to a 600x337 thumbnail, which flashed as a blurry frame of the incoming
// video. Holding needs no per-group asset guarantee, so it fixes MY without special-casing it.

#include "bkg-resource-rules.hpp"

namespace bkg {

enum class present_source_t {
	Clear, // nothing selected: drop the published texture
	Hold,  // render nothing; the previously published frame stays on screen
	Image, // present the image child: static resource, motion-off, or a bounded fallback
	Video, // present the video child
};

struct presentation_inputs_t {
	resource_type_t type = resource_type_t::RT_Unknown;
	bool motionEnabled = false;
	bool videoSourceCurrent = false;
	// The existing render gate (render_video), which trails first_video_frame_ready by one
	// tick on purpose: obs_source_get_width() > 0 only means a frame was queued, not that the
	// child has uploaded it as a texture, so presenting the video on that same tick can
	// publish a transparent frame. Do not collapse this into "first frame ready".
	bool renderVideoGate = false;
	bool videoError = false;
	bool hasHeldFrame = false; // a previously published frame exists to hold
};

constexpr present_source_t decide_present_source(const presentation_inputs_t &in)
{
	switch (in.type) {
	case resource_type_t::RT_Image:
		return present_source_t::Image;
	case resource_type_t::RT_Video:
		break;
	default:
		return present_source_t::Clear;
	}

	// motion-off makes the static frame the background itself; a missing video child means
	// creation failed and the image is all that is left.
	if (!in.motionEnabled || !in.videoSourceCurrent) {
		return present_source_t::Image;
	}

	// Checked before the error below so a child that already presented frames keeps its frozen
	// last frame on a late error, instead of jumping to a lower-resolution still.
	if (in.renderVideoGate) {
		return present_source_t::Video;
	}

	// Still waiting. An error means the first frame will never arrive, so stop holding a
	// background the user already switched away from; with nothing held (first-ever selection)
	// the static frame beats presenting nothing.
	if (in.videoError || !in.hasHeldFrame) {
		return present_source_t::Image;
	}

	return present_source_t::Hold;
}

namespace detail {
// Only exists so the rule that  turns on is checked in every plugin build via the
// static_asserts below.
constexpr presentation_inputs_t waiting_video(bool videoError, bool hasHeldFrame)
{
	presentation_inputs_t in{};
	in.type = resource_type_t::RT_Video;
	in.motionEnabled = true;
	in.videoSourceCurrent = true;
	in.videoError = videoError;
	in.hasHeldFrame = hasHeldFrame;
	return in;
}
}

static_assert(decide_present_source(detail::waiting_video(false, true)) == present_source_t::Hold);
static_assert(decide_present_source(detail::waiting_video(false, false)) == present_source_t::Image);
static_assert(decide_present_source(detail::waiting_video(true, true)) == present_source_t::Image);

}
