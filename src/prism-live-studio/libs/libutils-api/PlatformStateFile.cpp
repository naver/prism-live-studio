/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PlatformStateFile.h"
#include "libutils-api.h"

#include <QFile>
#include <QCborValue>
#include <QJsonDocument>

#ifdef Q_OS_WIN
#include <Windows.h>
#include <dpapi.h>
#include <limits>
#endif

namespace pls {

void clearPlatformStateBytes(QByteArray &bytes) noexcept
{
	if (bytes.isEmpty())
		return;
#ifdef Q_OS_WIN
	SecureZeroMemory(bytes.data(), bytes.size());
#else
	volatile char *data = bytes.data();
	for (qsizetype i = 0; i < bytes.size(); ++i)
		data[i] = 0;
#endif
	bytes.clear();
}

#ifdef Q_OS_WIN
static const auto kProtectedHeader = QByteArrayLiteral("PRISM-PLATFORM-DPAPI-1\n");

static bool transformPlatformState(QByteArray &bytes, bool protect)
{
	if (bytes.isEmpty() || static_cast<quint64>(bytes.size()) > (std::numeric_limits<DWORD>::max)())
		return false;
	DATA_BLOB input{static_cast<DWORD>(bytes.size()), reinterpret_cast<BYTE *>(bytes.data())};
	DATA_BLOB output{};
	const BOOL ok = protect ? CryptProtectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)
				: CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output);
	clearPlatformStateBytes(bytes);
	if (!ok)
		return false;
	bytes = QByteArray(reinterpret_cast<const char *>(output.pbData), output.cbData);
	SecureZeroMemory(output.pbData, output.cbData);
	LocalFree(output.pbData);
	return true;
}
#endif

PlatformStateFormat readPlatformStateFile(const QString &path, QJsonObject &root)
{
	root = {};
	QFile file(path);
	if (path.isEmpty())
		return PlatformStateFormat::Unreadable;
	if (!file.exists())
		return PlatformStateFormat::Current;
	if (!file.open(QIODevice::ReadOnly))
		return PlatformStateFormat::Unreadable;
	QByteArray bytes = file.readAll();
	if (file.error() != QFileDevice::NoError)
		return PlatformStateFormat::Unreadable;
	PlatformStateFormat format = PlatformStateFormat::Current;
#ifdef Q_OS_WIN
	if (bytes.startsWith(kProtectedHeader)) {
		bytes.remove(0, kProtectedHeader.size());
		if (!transformPlatformState(bytes, false))
			return PlatformStateFormat::Unreadable;
	} else {
		format = PlatformStateFormat::Legacy;
	}
#endif
	QCborParserError parseError;
	const auto cbor = QCborValue::fromCbor(bytes, &parseError);
	if (parseError.error == QCborError::NoError && cbor.isMap()) {
		root = cbor.toJsonValue().toObject();
	} else {
		const auto json = QJsonDocument::fromJson(bytes);
		if (json.isObject())
			root = json.object();
		else
			format = PlatformStateFormat::Unreadable;
	}
	clearPlatformStateBytes(bytes);
	return format;
}

bool writePlatformStateFile(const QString &path, const QJsonObject &root, QString *error)
{
	QByteArray bytes = QCborValue::fromJsonValue(root).toCbor();
#ifdef Q_OS_WIN
	if (!transformPlatformState(bytes, true)) {
		if (error)
			*error = QStringLiteral("Could not protect platform state for the current Windows user.");
		return false;
	}
	bytes.prepend(kProtectedHeader);
#endif
	return pls_write_data(path, bytes, error);
}

} // namespace pls
