/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include "libutils-export.h"

#include <QJsonObject>
#include <QString>

namespace pls {

// A legacy Windows file is rewritten with current-user protection after a successful load.
enum class PlatformStateFormat { Current, Legacy, Unreadable };
LIBUTILSAPI_API void clearPlatformStateBytes(QByteArray &bytes) noexcept;
LIBUTILSAPI_API PlatformStateFormat readPlatformStateFile(const QString &path, QJsonObject &root);
LIBUTILSAPI_API bool writePlatformStateFile(const QString &path, const QJsonObject &root, QString *error = nullptr);

} // namespace pls
