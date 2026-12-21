/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLSOUTPUTSETTINGGUIDEUTILS_H
#define PLSOUTPUTSETTINGGUIDEUTILS_H

#include <QString>

class QPixmap;
class QSize;

namespace pls_output_setting_guide {
QString text(const QString &key);
QString moduleFilePath(const char *relativePath);
QString platformImagePath(const QString &platformId);
QString platformBadgeImagePath();
QPixmap circularPixmap(const QPixmap &source, const QSize &targetSize, qreal devicePixelRatio);
}

#endif // PLSOUTPUTSETTINGGUIDEUTILS_H
