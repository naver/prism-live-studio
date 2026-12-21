/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSVerticalStreamStatsSource.h"

#include "PLSDualOutputManager.h"
#include <obs.hpp>

namespace {

struct VerticalOutputQuery {
	video_t *video;
	PLSVerticalStreamSnapshot &snapshot;
};

bool readVerticalOutput(void *param, obs_output_t *output)
{
	auto &query = *static_cast<VerticalOutputQuery *>(param);
	if (!(obs_output_get_flags(output) & OBS_OUTPUT_SERVICE) || !obs_output_active(output))
		return true;
	auto *encoder = obs_output_get_video_encoder(output);
	auto *video = encoder ? obs_encoder_parent_video(encoder) : obs_output_video(output);
	if (video != query.video)
		return true;

	query.snapshot.active = true;
	query.snapshot.reconnecting = obs_output_reconnecting(output);
	query.snapshot.totalBytes = obs_output_get_total_bytes(output);
	query.snapshot.totalFrames = obs_output_get_total_frames(output);
	query.snapshot.droppedFrames = obs_output_get_frames_dropped(output);
	return false;
}

class PLSVODirectStatsSource : public PLSVerticalStreamStatsSource {
public:
	void query(PLSVerticalStreamSnapshot &out) override
	{
		out = {};
		OBSCanvasAutoRelease canvas = PLSDualOutputManager::instance()->interfaceCanvasRef();
		if (canvas) {
			VerticalOutputQuery query{obs_canvas_get_video(canvas), out};
			if (query.video)
				obs_enum_outputs(readVerticalOutput, &query);
		}
	}
};

} // namespace

std::unique_ptr<PLSVerticalStreamStatsSource> createDefaultVerticalStreamStatsSource()
{
	return std::make_unique<PLSVODirectStatsSource>();
}
