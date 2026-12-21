/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QString>

#include <obs-module.h>

inline QString platformTr(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

inline QString platformTr(const QString &key)
{
	return QString::fromUtf8(obs_module_text(key.toUtf8().constData()));
}
