/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include "libresource.h"

namespace scene_template {
// Local user configuration supplies the SHA-256 of each authorized HTTPS URL.
QByteArray packageDigest(const QUrl &url);
QString verifiedPackageRoot(pls::rsm::Item item);
void keepInstalledPackages(pls::rsm::Item item);
bool publishPackage(pls::rsm::Item item, const QByteArray &digest, const QString &filePath, const QString &subdir, bool archive, QStringList &files);
}
