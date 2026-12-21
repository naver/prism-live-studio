/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "SceneTemplatePackages.h"
#include <obs-module.h>
#include <util/util.hpp>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QTemporaryDir>

namespace scene_template {
namespace {
QMutex rootsMutex;
QHash<QByteArray, std::shared_ptr<QTemporaryDir>> roots;

QByteArray packageKey(pls::rsm::Item item)
{
	QJsonArray key{item.dir(), item.itemId(), item.version()};
	for (const auto field : {"resourceUrl", "thumbnailUrl", "detailThumbnailUrl", "detailPreviewUrl"})
		key.append(item.attr(QString::fromLatin1(field)).toString());
	return QJsonDocument(key).toJson(QJsonDocument::Compact);
}

QString stageParent()
{
	BPtr<char> path = obs_module_config_path("assets");
	const auto dir = QString::fromUtf8(path.Get());
	return !dir.isEmpty() && QDir().mkpath(dir) ? dir : QString{};
}
}

QByteArray packageDigest(const QUrl &url)
{
	if (!url.isValid() || url.scheme() != QStringLiteral("https") || url.host().isEmpty())
		return {};
	// This file lives in the user's OBS plugin configuration, outside every download and extraction directory.
	static const auto pins = [] {
		BPtr<char> path = obs_module_config_path("package-sha256.json");
		QFile config(QString::fromUtf8(path.Get()));
		return config.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(config.readAll()).object() : QJsonObject{};
	}();
	const auto hex = pins.value(url.toString(QUrl::FullyEncoded)).toString().toLatin1().toLower();
	const auto digest = QByteArray::fromHex(hex);
	return digest.size() == 32 && digest.toHex() == hex ? digest : QByteArray{};
}

QString verifiedPackageRoot(pls::rsm::Item item)
{
	if (!item)
		return {};
	const auto key = packageKey(item);
	QMutexLocker lock(&rootsMutex);
	const auto root = roots.value(key);
	return root ? root->path() : QString{};
}

void keepInstalledPackages(pls::rsm::Item item)
{
	const auto key = packageKey(item);
	QMutexLocker lock(&rootsMutex);
	if (const auto root = roots.value(key))
		root->setAutoRemove(false);
}

bool publishPackage(pls::rsm::Item item, const QByteArray &digest, const QString &filePath, const QString &subdir, bool archive, QStringList &files)
{
	if (digest.size() != 32)
		return false;
	const auto parent = stageParent();
	if (parent.isEmpty())
		return false;
	QTemporaryDir staging(QDir(parent).filePath(QStringLiteral("stage-XXXXXX")));
	if (!staging.isValid())
		return false;
	const QString copy = staging.filePath(QStringLiteral("download"));
	if (!QFile::copy(filePath, copy))
		return false;
	QFile input(copy);
	QCryptographicHash hash(QCryptographicHash::Sha256);
	if (!input.open(QIODevice::ReadOnly) || !hash.addData(&input) || hash.result() != digest)
		return false;
	input.close();

	// Decode only this verified private copy. Publish a complete directory in one rename.
	const QString contents = staging.filePath(QStringLiteral("contents"));
	if (!QDir().mkdir(contents))
		return false;
	if (archive) {
		if (!pls::rsm::unzip(files, copy, contents))
			return false;
	} else if (!QFile::rename(copy, QDir(contents).filePath(QFileInfo(filePath).fileName()))) {
		return false;
	}

	const auto key = packageKey(item);
	QMutexLocker lock(&rootsMutex);
	auto &root = roots[key];
	if (!root)
		root = std::make_shared<QTemporaryDir>(QDir(parent).filePath(QStringLiteral("item-XXXXXX")));
	if (!root->isValid()) {
		roots.remove(key);
		return false;
	}
	const auto destination = root->filePath(subdir);
	return QDir(destination).exists() || QDir().rename(contents, destination);
}
}
