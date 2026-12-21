/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "FrontendStreamingState.h"
#include <atomic>

namespace {
std::atomic<obs_frontend_event> lastEvent{OBS_FRONTEND_EVENT_STREAMING_STOPPED};
}

void pls::observeStreamingEvent(obs_frontend_event event)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_STREAMING_STARTING:
	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
	case OBS_FRONTEND_EVENT_STREAMING_STOPPING:
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
		lastEvent.store(event);
		break;
	default:
		break;
	}
}

obs_frontend_event pls::frontendStreamingEvent()
{
	return lastEvent.load();
}

bool pls::frontendStreamingBusy()
{
	return frontendStreamingEvent() != OBS_FRONTEND_EVENT_STREAMING_STOPPED || obs_frontend_streaming_active();
}
