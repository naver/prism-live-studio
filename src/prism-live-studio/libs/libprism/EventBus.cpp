/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "EventBus.h"

LIBPRISM_API pls::EventBus *pls_event_bus()
{
	static pls::EventBus s_instance;
	return &s_instance;
}
