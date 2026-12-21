/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include "libprism-globals.h"
#include <obs-frontend-api.h>

namespace pls {
LIBPRISM_API void observeStreamingEvent(obs_frontend_event event);
LIBPRISM_API obs_frontend_event frontendStreamingEvent();
LIBPRISM_API bool frontendStreamingBusy();
}
