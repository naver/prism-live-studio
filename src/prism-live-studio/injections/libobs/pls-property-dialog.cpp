/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "pls-property-dialog.h"
#include <assert.h>

namespace {
close_property_t g_close_obs_property;
close_property_t g_close_prism_property;
}

void pls_handle_close_obs_property_request(close_property_t cb)
{
	g_close_obs_property = cb;
}

void pls_close_prism_property_dialog(bool *all_closed)
{
	assert(all_closed);
	if (g_close_prism_property)
		g_close_prism_property(all_closed);
}

void pls_handler_close_prism_property_request(close_property_t cb)
{
	g_close_prism_property = cb;
}

void pls_close_obs_property_dialog(bool *all_closed)
{
	assert(all_closed);
	if (g_close_obs_property)
		g_close_obs_property(all_closed);
}