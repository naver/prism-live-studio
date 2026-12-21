/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QString>
#include <liblog.h>

namespace pls {
inline void logChannelLoginFailure(const QString &platformName)
{
	PLS_ERROR("ChannelDashboard", "channel login failed: %s", qUtf8Printable(platformName));
}
}
