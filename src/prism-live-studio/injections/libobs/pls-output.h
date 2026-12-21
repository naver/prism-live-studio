/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include "obs.h"
#include "obs-output.h"

#ifdef __cplusplus
extern "C" {
#endif

EXPORT void pls_on_stream_started();
EXPORT void pls_on_stream_stopped();
EXPORT bool pls_is_streaming();

#ifdef __cplusplus
}
#endif
