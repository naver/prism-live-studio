/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSOutputSettingGuideIcon.h"

#include "PLSOutputSettingGuideUtils.h"

#include <QColor>
#include <QIcon>
#include <QPainter>
#include <QResizeEvent>
#include <QSize>

namespace {
constexpr int kAvatarSize = 34;
constexpr int kBadgeSize = 18;
constexpr int kBadgeOffsetX = 22;
constexpr int kBadgeOffsetY = 16;
constexpr QSize kAvatarOnlySize(kAvatarSize, kAvatarSize);
constexpr QSize kPlatformIconSize(kBadgeOffsetX + kBadgeSize, kAvatarSize);

QPixmap loadPixmap(const QString &path, const QSize &logicalSize, qreal devicePixelRatio)
{
	if (path.isEmpty() || logicalSize.isEmpty())
		return {};

	const QSize pixelSize(qRound(logicalSize.width() * devicePixelRatio), qRound(logicalSize.height() * devicePixelRatio));
	QPixmap pixmap = QIcon(path).pixmap(pixelSize);
	if (!pixmap.isNull())
		pixmap.setDevicePixelRatio(devicePixelRatio);
	return pixmap;
}
}

PLSOutputSettingGuideIcon::PLSOutputSettingGuideIcon(QWidget *parent) : QLabel(parent)
{
	setAlignment(Qt::AlignCenter);
	setFocusPolicy(Qt::NoFocus);
}

void PLSOutputSettingGuideIcon::setPixmapPaths(const QString &avatarPath, const QString &badgePath)
{
	m_avatarPath = avatarPath;
	m_badgePath = badgePath;
	setFixedSize(kPlatformIconSize);
	rebuildPixmapCache();
	update();
}

void PLSOutputSettingGuideIcon::paintEvent(QPaintEvent *event)
{
	Q_UNUSED(event);

	const qreal devicePixelRatio = qMax(devicePixelRatioF(), 1.0);
	if (!qFuzzyCompare(m_cachedDevicePixelRatio, devicePixelRatio))
		rebuildPixmapCache();

	QPainter painter(this);
	painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);

	const QRect avatarRect(QPoint(0, 0), kAvatarOnlySize);
	const QRect badgeRect(kBadgeOffsetX, kBadgeOffsetY, kBadgeSize, kBadgeSize);
	if (m_avatar.isNull()) {
		painter.setPen(Qt::NoPen);
		painter.setBrush(QColor(89, 89, 89));
		painter.drawEllipse(avatarRect);
	} else {
		painter.drawPixmap(avatarRect, m_avatar);
	}

	if (!m_badge.isNull())
		painter.drawPixmap(badgeRect, m_badge);

	if (!isEnabled()) {
		painter.setPen(Qt::NoPen);
		painter.setBrush(QColor(10, 10, 10, 50));
		painter.drawEllipse(avatarRect);
		if (!m_badge.isNull())
			painter.drawEllipse(badgeRect);
	}
}

void PLSOutputSettingGuideIcon::resizeEvent(QResizeEvent *event)
{
	QLabel::resizeEvent(event);
	rebuildPixmapCache();
}

void PLSOutputSettingGuideIcon::rebuildPixmapCache()
{
	const qreal devicePixelRatio = qMax(devicePixelRatioF(), 1.0);
	const QPixmap avatar = loadPixmap(m_avatarPath, QSize(kAvatarSize, kAvatarSize), devicePixelRatio);
	const QPixmap badge = loadPixmap(m_badgePath, QSize(kBadgeSize, kBadgeSize), devicePixelRatio);
	m_avatar = pls_output_setting_guide::circularPixmap(avatar, QSize(kAvatarSize, kAvatarSize), devicePixelRatio);
	m_badge = pls_output_setting_guide::circularPixmap(badge, QSize(kBadgeSize, kBadgeSize), devicePixelRatio);
	m_cachedDevicePixelRatio = devicePixelRatio;
}
