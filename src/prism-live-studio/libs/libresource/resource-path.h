/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

// -- ai generated begin
#include <QDir>
#include <QFileInfo>
#include <QString>

#include <optional>

namespace pls::rsm::detail {

inline bool isSafeResourceId(const QString &id)
{
	if (id.isEmpty() || id == QStringLiteral(".") || id == QStringLiteral("..") || id.endsWith(QLatin1Char('.')) || id.endsWith(QLatin1Char(' ')))
		return false;

	for (const auto character : id) {
		const auto value = character.unicode();
		if (value < 0x20 || character == QLatin1Char('/') || character == QLatin1Char('\\') || character == QLatin1Char(':') || character == QLatin1Char('<') ||
		    character == QLatin1Char('>') || character == QLatin1Char('"') || character == QLatin1Char('|') || character == QLatin1Char('?') || character == QLatin1Char('*'))
			return false;
	}

	QString deviceName = id.section(QLatin1Char('.'), 0, 0);
	while (deviceName.endsWith(QLatin1Char(' ')) || deviceName.endsWith(QLatin1Char('.')))
		deviceName.chop(1);
	deviceName = deviceName.toUpper();
	if (deviceName == QStringLiteral("CON") || deviceName == QStringLiteral("PRN") || deviceName == QStringLiteral("AUX") || deviceName == QStringLiteral("NUL"))
		return false;
	if (deviceName.size() == 4 && (deviceName.startsWith(QStringLiteral("COM")) || deviceName.startsWith(QStringLiteral("LPT"))) && deviceName.at(3) >= QLatin1Char('1') &&
	    deviceName.at(3) <= QLatin1Char('9'))
		return false;

	return true;
}

struct ResolvedResourceDownloadPaths {
	QString filePath;
	QString tempFilePath;
};

inline QString resolvedPath(const QString &path)
{
	if (path.isEmpty())
		return {};

	QString unresolvedSuffix;
	QString existingPath = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
	while (true) {
		const QFileInfo currentInfo(existingPath);
		if (currentInfo.exists() || currentInfo.isSymLink())
			break;

		const QString parentPath = currentInfo.dir().absolutePath();
		if (parentPath == existingPath || currentInfo.fileName().isEmpty())
			return {};
		unresolvedSuffix.prepend(QLatin1Char('/') + currentInfo.fileName());
		existingPath = parentPath;
	}

	const QFileInfo existingInfo(existingPath);
	const QString canonicalPath = existingInfo.canonicalFilePath();
	if (canonicalPath.isEmpty() || (!unresolvedSuffix.isEmpty() && !existingInfo.isDir()))
		return {};

	return QDir::cleanPath(QDir(canonicalPath).filePath(unresolvedSuffix.mid(1)));
}

inline bool isResolvedPathWithinRoot(const QString &root, const QString &candidate, bool allowRoot)
{
#ifdef Q_OS_WIN
	constexpr auto caseSensitivity = Qt::CaseInsensitive;
#else
	constexpr auto caseSensitivity = Qt::CaseSensitive;
#endif
	if (candidate.compare(root, caseSensitivity) == 0)
		return allowRoot;

	QString rootPrefix = root;
	if (!rootPrefix.endsWith(QLatin1Char('/')))
		rootPrefix.append(QLatin1Char('/'));
	return candidate.startsWith(rootPrefix, caseSensitivity);
}

inline bool isResourcePathLexicallyWithinRoot(const QString &rootPath, const QString &path, bool allowRoot)
{
	if (rootPath.isEmpty() || path.isEmpty())
		return false;

	const QString root = QDir::cleanPath(QFileInfo(rootPath).absoluteFilePath());
	const QString candidate = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
	return isResolvedPathWithinRoot(root, candidate, allowRoot);
}

inline QString resolveResourcePathWithinResolvedRootImpl(const QString &rootPath, const QString &path, const QString &resolvedRoot, bool allowRoot)
{
	if (!isResourcePathLexicallyWithinRoot(rootPath, path, allowRoot) || resolvedRoot.isEmpty())
		return {};

	const QString candidate = resolvedPath(path);
	return !candidate.isEmpty() && isResolvedPathWithinRoot(resolvedRoot, candidate, allowRoot) ? candidate : QString();
}

inline QString resolveResourcePathWithinRootImpl(const QString &rootPath, const QString &path, bool allowRoot)
{
	if (!isResourcePathLexicallyWithinRoot(rootPath, path, allowRoot))
		return {};

	const QString root = resolvedPath(rootPath);
	const QString candidate = resolvedPath(path);
	return !root.isEmpty() && !candidate.isEmpty() && isResolvedPathWithinRoot(root, candidate, allowRoot) ? candidate : QString();
}

inline bool isResourcePathWithinResolvedRootImpl(const QString &rootPath, const QString &path, const QString &resolvedRoot, bool allowRoot)
{
	return !resolveResourcePathWithinResolvedRootImpl(rootPath, path, resolvedRoot, allowRoot).isEmpty();
}

inline bool isResourcePathWithinRootImpl(const QString &rootPath, const QString &path, bool allowRoot)
{
	return !resolveResourcePathWithinRootImpl(rootPath, path, allowRoot).isEmpty();
}

inline QString resolveResourcePathWithinRoot(const QString &rootPath, const QString &path, const QString &resolvedRoot)
{
	return resolveResourcePathWithinResolvedRootImpl(rootPath, path, resolvedRoot, true);
}

inline QString resolvedDownloadPath(const QString &path, const QString &resolvedParent)
{
	const QFileInfo fileInfo(path);
	if (fileInfo.exists() || fileInfo.isSymLink())
		return fileInfo.canonicalFilePath();
	return QDir(resolvedParent).filePath(fileInfo.fileName());
}

inline QString resolvedDownloadFilePath(const QString &path, const QString &resolvedParent)
{
	const QFileInfo fileInfo(path);
	if (fileInfo.isSymLink() || !fileInfo.exists())
		return QDir(resolvedParent).filePath(fileInfo.fileName());
	return fileInfo.canonicalFilePath();
}

inline std::optional<ResolvedResourceDownloadPaths> resolveResourceDownloadPathsWithinRoot(const QString &rootPath, const QString &path, const QString &resolvedRoot)
{
	if (rootPath.isEmpty() || path.isEmpty() || resolvedRoot.isEmpty())
		return std::nullopt;

	const QString filePath = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
	const QString tempFilePath = filePath + QStringLiteral(".temp");
	if (!isResourcePathLexicallyWithinRoot(rootPath, filePath, false) || !isResourcePathLexicallyWithinRoot(rootPath, tempFilePath, false))
		return std::nullopt;

	const QString parentPath = QFileInfo(filePath).dir().absolutePath();
	const QString resolvedParent = resolvedPath(parentPath);
	if (resolvedParent.isEmpty() || !isResolvedPathWithinRoot(resolvedRoot, resolvedParent, true))
		return std::nullopt;

	const QString resolvedFilePath = resolvedDownloadFilePath(filePath, resolvedParent);
	const QString resolvedTempFilePath = resolvedDownloadPath(tempFilePath, resolvedParent);
	if (resolvedFilePath.isEmpty() || resolvedTempFilePath.isEmpty() || !isResolvedPathWithinRoot(resolvedRoot, resolvedFilePath, false) ||
	    !isResolvedPathWithinRoot(resolvedRoot, resolvedTempFilePath, false))
		return std::nullopt;

	return ResolvedResourceDownloadPaths{resolvedFilePath, resolvedTempFilePath};
}

inline bool isResourceDownloadPathsWithinResolvedParent(const QString &resolvedRoot, const QString &resolvedParent, const QString &filePath, const QString &tempFilePath)
{
	if (resolvedRoot.isEmpty() || resolvedParent.isEmpty() || !isResourcePathLexicallyWithinRoot(resolvedRoot, filePath, false) ||
	    !isResourcePathLexicallyWithinRoot(resolvedRoot, tempFilePath, false))
		return false;

	const QString parentPath = QFileInfo(filePath).dir().absolutePath();
	const QString resolvedCurrentParent = resolvedPath(parentPath);
	if (resolvedCurrentParent.isEmpty() || resolvedCurrentParent != resolvedParent || !isResolvedPathWithinRoot(resolvedRoot, resolvedCurrentParent, true))
		return false;

	const QString resolvedFilePath = resolvedDownloadFilePath(filePath, resolvedCurrentParent);
	const QString resolvedTempFilePath = resolvedDownloadPath(tempFilePath, resolvedCurrentParent);
	return !resolvedFilePath.isEmpty() && !resolvedTempFilePath.isEmpty() && isResolvedPathWithinRoot(resolvedRoot, resolvedFilePath, false) &&
	       isResolvedPathWithinRoot(resolvedRoot, resolvedTempFilePath, false);
}

inline bool isResourcePathWithinRoot(const QString &rootPath, const QString &path)
{
	return isResourcePathWithinRootImpl(rootPath, path, true);
}

inline bool isResourcePathWithinRoot(const QString &rootPath, const QString &path, const QString &resolvedRoot)
{
	return isResourcePathWithinResolvedRootImpl(rootPath, path, resolvedRoot, true);
}

inline bool isResourceFilePathWithinRoot(const QString &rootPath, const QString &path)
{
	return isResourcePathWithinRootImpl(rootPath, path, false);
}

inline bool isResourceFilePathWithinRoot(const QString &rootPath, const QString &path, const QString &resolvedRoot)
{
	if (resolvedRoot.isEmpty() || (!isResourcePathLexicallyWithinRoot(rootPath, path, false) && !isResourcePathLexicallyWithinRoot(resolvedRoot, path, false)))
		return false;

	const QString resolvedCandidate = resolvedPath(path);
	return !resolvedCandidate.isEmpty() && isResolvedPathWithinRoot(resolvedRoot, resolvedCandidate, false);
}

inline bool isResourceDownloadPathWithinRoot(const QString &rootPath, const QString &path, const QString &resolvedRoot)
{
	return resolveResourceDownloadPathsWithinRoot(rootPath, path, resolvedRoot).has_value();
}

inline bool isResourceDownloadPathWithinRoot(const QString &rootPath, const QString &path)
{
	const auto resolvedRoot = resolvedPath(rootPath);
	return !resolvedRoot.isEmpty() && resolveResourceDownloadPathsWithinRoot(rootPath, path, resolvedRoot).has_value();
}

} // namespace pls::rsm::detail
// -- ai generated end
