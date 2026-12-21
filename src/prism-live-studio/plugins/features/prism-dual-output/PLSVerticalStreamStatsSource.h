/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <cstdint>
#include <memory>

// One tick of vertical-stream output statistics, rendered by the Vertical Stats
// dock. The counters are cumulative from the moment the
// vertical stream output started; the dock itself derives the bitrate from
// totalBytes deltas between ticks.
struct PLSVerticalStreamSnapshot {
	bool active = false;       // the vertical stream is live
	bool reconnecting = false; // live but in a reconnect window (error styling)
	uint64_t totalBytes = 0;   // bytes sent (Total Data column, bitrate source)
	int totalFrames = 0;       // frames handed to the output
	int droppedFrames = 0;     // frames dropped for network congestion
};

// Statistics for an active streaming output bound to the vertical canvas.
class PLSVerticalStreamStatsSource {
public:
	virtual ~PLSVerticalStreamStatsSource() = default;

	virtual void query(PLSVerticalStreamSnapshot &out) = 0;
};

std::unique_ptr<PLSVerticalStreamStatsSource> createDefaultVerticalStreamStatsSource();
