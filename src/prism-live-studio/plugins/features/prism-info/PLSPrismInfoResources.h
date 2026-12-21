/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLSPRISMINFORESOURCES_H
#define PLSPRISMINFORESOURCES_H

#include <libprism.h>
#include <QString>

inline QString prismInfoImagePath(const char *relativePath)
{
	if (!relativePath || !*relativePath)
		return {};

	return QStringLiteral("prism-info:images/%1").arg(QString::fromUtf8(relativePath));
}

inline QString prismInfoImageStyleUrl(const char *relativePath)
{
	return QStringLiteral("url(\"%1\")").arg(prismInfoImagePath(relativePath));
}

inline QString prismInfoMenuImagePath(const char *fileName)
{
	if (!fileName || !*fileName)
		return {};

	return QStringLiteral("prism-info:images/%1/help-menu/%2").arg(pls_theme_resource_dir(), QString::fromUtf8(fileName));
}

#endif // PLSPRISMINFORESOURCES_H
