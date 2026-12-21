/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSOutputSettingGuideUtils.h"

#include <liblog.h>
#include <obs-module.h>
#include <util/bmem.h>

#include <QByteArray>
#include <QFile>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

namespace {
constexpr const char *kLogModule = "PLSOutputSettingGuide";
}

namespace pls_output_setting_guide {
QString text(const QString &key)
{
	const QByteArray keyUtf8 = key.toUtf8();
	const char *translated = obs_module_text(keyUtf8.constData());
	return QString::fromUtf8(translated ? translated : keyUtf8.constData());
}

QString moduleFilePath(const char *relativePath)
{
	char *path = obs_module_file(relativePath);
	QString result = path ? QString::fromUtf8(path) : QString();
	bfree(path);
	return result;
}

QString platformImagePath(const QString &platformId)
{
	const QString imageBaseName = QStringLiteral("resources/images/Dark/output-setting-guide/platform-%1").arg(platformId.toLower());
	for (const QString &extension : {QStringLiteral(".svg"), QStringLiteral(".png")}) {
		const QByteArray relativePath = (imageBaseName + extension).toUtf8();
		const QString path = moduleFilePath(relativePath.constData());
		if (QFile::exists(path))
			return path;
	}

	PLS_WARN(kLogModule, "Platform image is missing. platformId=%s, base path=%s", platformId.toUtf8().constData(), imageBaseName.toUtf8().constData());
	return QString();
}

QString platformBadgeImagePath()
{
	const QString path = moduleFilePath("resources/images/Dark/output-setting-guide/ic-platform-r-normal.svg");
	if (!QFile::exists(path))
		PLS_WARN(kLogModule, "Platform badge image is missing. path=%s", path.toUtf8().constData());
	return path;
}

QPixmap circularPixmap(const QPixmap &source, const QSize &targetSize, qreal devicePixelRatio)
{
	if (source.isNull() || targetSize.isEmpty())
		return QPixmap();

	const qreal effectiveDevicePixelRatio = qMax(devicePixelRatio, 1.0);
	const QSize pixelSize(qRound(targetSize.width() * effectiveDevicePixelRatio), qRound(targetSize.height() * effectiveDevicePixelRatio));
	QPixmap scaled = source.scaled(pixelSize, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
	scaled.setDevicePixelRatio(1.0);

	QPixmap result(pixelSize);
	result.fill(Qt::transparent);

	QPainter painter(&result);
	painter.setRenderHint(QPainter::Antialiasing);
	QPainterPath path;
	path.addEllipse(0, 0, pixelSize.width(), pixelSize.height());
	painter.setClipPath(path);
	painter.drawPixmap((pixelSize.width() - scaled.width()) / 2, (pixelSize.height() - scaled.height()) / 2, scaled);
	painter.end();

	result.setDevicePixelRatio(effectiveDevicePixelRatio);
	return result;
}
}
