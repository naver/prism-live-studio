/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "pls-output.h"
#include <atomic>

namespace {
std::atomic_bool g_streamStarted = false;
}

void pls_on_stream_started()
{
	g_streamStarted = true;
}

void pls_on_stream_stopped()
{
	g_streamStarted = false;
}

bool pls_is_streaming()
{
	return g_streamStarted.load();
}
