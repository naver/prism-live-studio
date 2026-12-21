/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "ComplexHeaderIcon.h"

#include <QEvent>
#include <QImage>
#include <QLinearGradient>
#include <QMap>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QResizeEvent>
#include <QStringList>
#include <QSvgRenderer>
#include <QTimer>
#include <QtMath>

#include <IOBSThemeAPI.h>
#include <liblog.h>
#include <libprism.h>

namespace {
constexpr int kIconSize = 36;
constexpr int kPlatformIconSize = 30;
// Derive all status geometry from the 36px canvas to keep the ring, image, and badge aligned.
constexpr qreal kPlatformContentPadding = 2.0;
constexpr qreal kPlatformDrawSize = kPlatformIconSize - kPlatformContentPadding * 2.0;
constexpr qreal kPlatformDrawInset = (kIconSize - kPlatformDrawSize) / 2.0;
constexpr qreal kRingWidth = 31.2; // Design-spec SVG outer-ring diameter.
constexpr qreal kRingHeight = kRingWidth;
constexpr qreal kRingThickness = 1.0;
constexpr qreal kRingHorizontalInset = (kIconSize - kRingWidth) / 2.0;
constexpr qreal kRingVerticalInset = (kIconSize - kRingHeight) / 2.0;
constexpr int kBadgeHeight = 12;
constexpr qreal kBadgeTop = kIconSize - kBadgeHeight;
constexpr qreal kStatusRenderScale = 2.0;
constexpr int kMaxLoadingPixmapCacheEntries = 96;

QMap<QString, QPixmap> &loadingPixmapCache()
{
	static QMap<QString, QPixmap> cache;
	return cache;
}

QColor themeColor(const QString &name, const QColor &fallback)
{
	if (const auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme) {
		const QColor color = theme->color(name);
		if (color.isValid())
			return color;
	}
	return fallback;
}

QLinearGradient liveRingGradient(const QRectF &rect)
{
	QLinearGradient gradient(rect.center().x(), rect.bottom(), rect.center().x(), rect.top());
	gradient.setColorAt(0.0, QColor(QStringLiteral("#F8FE65")));
	gradient.setColorAt(0.495, QColor(QStringLiteral("#4DFA73")));
	gradient.setColorAt(1.0, QColor(QStringLiteral("#3571FC")));
	return gradient;
}

QSvgRenderer &statusBadgeRenderer(bool live)
{
	static QSvgRenderer liveRenderer(QStringLiteral(":/prism-platform/badge-live.svg"));
	static QSvgRenderer endedRenderer(QStringLiteral(":/prism-platform/badge-ended.svg"));
	return live ? liveRenderer : endedRenderer;
}

void drawStatusRing(QPainter &painter, const QRectF &ringRect, qreal ringThickness, bool live, const QColor &color)
{
	painter.save();
	painter.setRenderHint(QPainter::Antialiasing);
	QPen ringPen(live ? QBrush(liveRingGradient(ringRect)) : QBrush(color), ringThickness);
	painter.setBrush(Qt::NoBrush);
	painter.setPen(ringPen);
	painter.drawEllipse(ringRect);
	painter.restore();
}

QPixmap &getCubePixmap(QPixmap &pixmap)
{
	const int cube = qMin(pixmap.width(), pixmap.height());
	const QRect cubeRect((pixmap.width() - cube) / 2, (pixmap.height() - cube) / 2, cube, cube);
	pixmap = pixmap.copy(cubeRect);
	return pixmap;
}

QPixmap &circleMaskPixmap(QPixmap &pixmap)
{
	const QSize pixmapSize = pixmap.size();
	QPixmap image(pixmapSize);
	image.fill(Qt::transparent);

	QPainter painter(&image);
	painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
	QPainterPath path;
	path.addRoundedRect(image.rect(), pixmapSize.width() / 2.0, pixmapSize.height() / 2.0);
	painter.setClipPath(path);
	painter.drawPixmap(image.rect(), pixmap);

	pixmap = image;
	return pixmap;
}

void sharpPix(QPixmap &pixmap, bool isBigPixmap)
{
	if (pixmap.isNull())
		return;

	if (isBigPixmap && pixmap.width() != pixmap.height())
		getCubePixmap(pixmap);

	circleMaskPixmap(pixmap);
}
}

ComplexHeaderIcon::ComplexHeaderIcon(QWidget *parent) : QLabel(parent)
{
	constexpr int kLoadingFrameIntervalMs = 435;
	setAlignment(Qt::AlignCenter);
	setFocusPolicy(Qt::NoFocus);
	m_loadingTimer = new QTimer(this);
	m_loadingTimer->setInterval(kLoadingFrameIntervalMs);
	connect(m_loadingTimer, &QTimer::timeout, this, [this]() {
		constexpr int kLoadingFrameCount = 3;
		m_loadingIndex = (m_loadingIndex + 1) % kLoadingFrameCount;
		update();
	});
}

void ComplexHeaderIcon::setPixmaps(const QPixmap &avatar, const QPixmap &badge, const QString &platformId)
{
	m_avatar = avatar;
	m_badge = badge;
	m_platformId = platformId;
	updatePixmap();
}

void ComplexHeaderIcon::setIconOnly(bool iconOnly)
{
	if (m_iconOnly == iconOnly)
		return;
	m_iconOnly = iconOnly;
	updatePixmap();
}

void ComplexHeaderIcon::setStatus(Status status)
{
	if (m_status == status)
		return;
	m_status = status;
	update();
}

void ComplexHeaderIcon::setLoading(bool loading)
{
	if (m_loading == loading)
		return;
	m_loading = loading;
	if (m_loading) {
		m_loadingIndex = 0;
	} else {
		m_loadingTimer->stop();
	}
	update();
}

void ComplexHeaderIcon::clearLoadingCache()
{
	loadingPixmapCache().clear();
}

void ComplexHeaderIcon::changeEvent(QEvent *event)
{
	QLabel::changeEvent(event);
	if (event->type() == QEvent::EnabledChange)
		updatePixmap();
}

void ComplexHeaderIcon::paintEvent(QPaintEvent *)
{
	QPainter painter(this);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.setRenderHint(QPainter::SmoothPixmapTransform);
	drawStatus(painter);
}

void ComplexHeaderIcon::drawStatus(QPainter &painter)
{
	const qreal scale = qMin(width() / static_cast<qreal>(kIconSize), height() / static_cast<qreal>(kIconSize));
	const qreal xOffset = (width() - kIconSize * scale) / 2.0;
	const qreal yOffset = (height() - kIconSize * scale) / 2.0;
	const qreal deviceScale = window() ? window()->devicePixelRatioF() : devicePixelRatioF();
	const QSize targetSize(qCeil(kIconSize * scale * deviceScale), qCeil(kIconSize * scale * deviceScale));
	if (targetSize.isEmpty())
		return;
	if (m_loading) {
		const QPixmap pixmap = loadingPixmap(targetSize, scale, deviceScale);
		if (!pixmap.isNull()) {
			painter.drawPixmap(QPointF(xOffset, yOffset), pixmap);
			if (!m_loadingTimer->isActive())
				m_loadingTimer->start();
			return;
		}
		m_loadingTimer->stop();
	}
	if (m_paintObj.mViewPixmap.isNull() || m_paintObj.dpi != deviceScale)
		updatePixmap(false);
	const QSize renderSize = targetSize * kStatusRenderScale;
	QImage statusImage(renderSize, QImage::Format_ARGB32_Premultiplied);
	statusImage.fill(Qt::transparent);

	QPainter statusPainter(&statusImage);
	statusPainter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
	const qreal renderScale = scale * deviceScale * kStatusRenderScale;
	statusPainter.scale(renderScale, renderScale);
	drawStatusContent(statusPainter);
	statusPainter.end();

	statusImage = statusImage.scaled(targetSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
	statusImage.setDevicePixelRatio(deviceScale);
	painter.drawImage(QPointF(xOffset, yOffset), statusImage);
}

QPixmap ComplexHeaderIcon::loadingPixmap(const QSize &targetSize, qreal scale, qreal deviceScale)
{
	const auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
	const QString cacheKey = QStringLiteral("prism-platform/channel-badge/loading/%1/%2/%3x%4/dpr=%5/theme=%6/enabled=%7/badge=%8/avatar=%9/iconOnly=%10")
					 .arg(m_platformId)
					 .arg(m_loadingIndex)
					 .arg(width())
					 .arg(height())
					 .arg(deviceScale, 0, 'g', 17)
					 .arg(theme ? theme->id() : QString{})
					 .arg(isEnabled() ? 1 : 0)
					 .arg(m_badge.cacheKey())
					 .arg(m_avatar.cacheKey())
					 .arg(m_iconOnly ? 1 : 0);
	auto &cache = loadingPixmapCache();
	if (const auto cached = cache.constFind(cacheKey); cached != cache.cend())
		return cached.value();

	// Keep a null entry on failure so the same context is not retried on every paint.
	if (cache.size() >= kMaxLoadingPixmapCacheEntries)
		cache.clear();
	QPixmap &pixmap = cache[cacheKey];
	static const QStringList frameNames{QStringLiteral("left"), QStringLiteral("middle"), QStringLiteral("right")};
	const QString path = QStringLiteral("prism-platform:images/channels/loading-%1.svg").arg(frameNames[m_loadingIndex]);
	QSvgRenderer renderer;
	if (!renderer.load(path) || renderer.animated()) {
		PLS_WARN("ChannelDashboard", "Invalid static Loading resource: %s", qUtf8Printable(path));
		return {};
	}

	const QSize renderSize = targetSize * kStatusRenderScale;
	QImage frameImage(renderSize, QImage::Format_ARGB32_Premultiplied);
	if (frameImage.isNull())
		return {};
	frameImage.fill(Qt::transparent);
	updatePixmap(false);
	const qreal renderScale = scale * deviceScale * kStatusRenderScale;
	constexpr qreal kLoadingWidth = 26.0;
	const QRectF loadingRect((kIconSize - kLoadingWidth) / 2.0, kBadgeTop, kLoadingWidth, kBadgeHeight);
	{
		QPainter framePainter(&frameImage);
		framePainter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
		framePainter.scale(renderScale, renderScale);
		drawStatusContent(framePainter);
		renderer.render(&framePainter, loadingRect);
	}
	pixmap = QPixmap::fromImage(frameImage.scaled(targetSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
	if (!pixmap.isNull())
		pixmap.setDevicePixelRatio(deviceScale);
	return pixmap;
}

void ComplexHeaderIcon::drawStatusContent(QPainter &painter) const
{
	const QRectF platformRect(kPlatformDrawInset, kPlatformDrawInset, kPlatformDrawSize, kPlatformDrawSize);
	const QRectF ringRect(kRingHorizontalInset, kRingVerticalInset, kRingWidth, kRingHeight);
	const bool live = m_status == Status::Live || m_loading;
	const QColor ringColor = m_status == Status::Open ? themeColor(QStringLiteral("--primary_lighter"), QColor(0xef, 0xfc, 0x35))
									  : QColor(QStringLiteral("#707070"));
	drawStatusRing(painter, ringRect, kRingThickness, live, ringColor);
	if (!m_paintObj.mViewPixmap.isNull())
		painter.drawPixmap(platformRect, m_paintObj.mViewPixmap, m_paintObj.mViewPixmap.rect());

	if (m_loading)
		return;

	if (m_status == Status::Live || m_status == Status::UnexpectedEnded) {
		const bool live = m_status == Status::Live;
		const QSizeF badgeSize = live ? QSizeF(27.0, kBadgeHeight) : QSizeF(36.0, kBadgeHeight);
		const QRectF badgeRect((kIconSize - badgeSize.width()) / 2.0, kBadgeTop, badgeSize.width(), badgeSize.height());
		statusBadgeRenderer(live).render(&painter, badgeRect);
	}
}

void ComplexHeaderIcon::resizeEvent(QResizeEvent *event)
{
	QLabel::resizeEvent(event);
	updatePixmap();
}

void ComplexHeaderIcon::updatePixmap(bool requestUpdate)
{
	if (size().isEmpty())
		return;

	const qreal scaleFactor = window() ? window()->devicePixelRatioF() : devicePixelRatioF();
	const QSize sourceSize = (m_iconOnly ? QSize(kPlatformIconSize, kPlatformIconSize) : rect().size()) * scaleFactor;
	const QSize contentSize = (m_iconOnly ? QSize(kPlatformIconSize, kPlatformIconSize) : contentsRect().size()) * scaleFactor;
	PaintObject painterObj = m_paintObj;
	painterObj.isEnabled = isEnabled();
	painterObj.mIconOnly = m_iconOnly;
	painterObj.mContentRect = QRect(QPoint(0, 0), contentSize);
	painterObj.mRect = QRect(QPoint(0, 0), sourceSize);
	painterObj.width = sourceSize.width();
	painterObj.height = sourceSize.height();
	painterObj.dpi = scaleFactor;

	if (m_iconOnly) {
		painterObj.mBigPix = QPixmap();
	} else {
		const QSize bigPixmapSize = painterObj.mPixSize * 4;
		painterObj.mBigPix = m_avatar;
		if (painterObj.mBigPix.isNull()) {
			painterObj.mBigPix = QPixmap(bigPixmapSize);
			painterObj.mBigPix.fill(QColor(89, 89, 89));
		} else if (painterObj.mBigPix.size() != bigPixmapSize) {
			painterObj.mBigPix = painterObj.mBigPix.scaled(bigPixmapSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
		}
		sharpPix(painterObj.mBigPix, true);
	}

	painterObj.mSmallPix = m_badge;
	if (m_iconOnly) {
		if (!painterObj.mSmallPix.isNull()) {
			const QSize targetSize = painterObj.mRect.size();
			if (painterObj.mSmallPix.size() != targetSize)
				painterObj.mSmallPix = painterObj.mSmallPix.scaled(targetSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
		}
	} else {
		const QSize displayBadgeSize = painterObj.mPlatPixSize * painterObj.dpi;
		if (!painterObj.mSmallPix.isNull() && painterObj.mSmallPix.size() != displayBadgeSize) {
			painterObj.mSmallPix = painterObj.mSmallPix.scaled(displayBadgeSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
			painterObj.mSmallPix.setDevicePixelRatio(painterObj.dpi);
		}
	}
	sharpPix(painterObj.mSmallPix, false);

	painterObj.mViewPixmap = QPixmap(painterObj.width, painterObj.height);
	painterObj.mViewPixmap.fill(Qt::transparent);
	drawOnDevice(painterObj);
	m_paintObj = painterObj;
	if (requestUpdate)
		update();
}

void ComplexHeaderIcon::drawOnDevice(PaintObject &painterObj)
{
	QPainter painter(&painterObj.mViewPixmap);
	painter.setBrush(Qt::transparent);
	painter.setPen(Qt::transparent);
	painter.setRenderHint(QPainter::Antialiasing);
	const QRect rect = painterObj.mUseContentsRect ? painterObj.mContentRect : painterObj.mRect;
	if (painterObj.mIconOnly) {
		if (!painterObj.mSmallPix.isNull()) {
			const QPixmap pixmap = painterObj.mSmallPix.scaled(rect.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
			painter.drawPixmap(rect, pixmap);
			if (!painterObj.isEnabled) {
				painter.setBrush(QColor(10, 10, 10, 50));
				painter.drawEllipse(rect);
			}
		}
		return;
	}
	const QRect imageRect = rect.adjusted(painterObj.mPadding * painterObj.dpi, painterObj.mPadding * painterObj.dpi,
					      -painterObj.mPadding * painterObj.dpi, -painterObj.mPadding * painterObj.dpi);
	if (!painterObj.mBigPix.isNull()) {
		painter.save();
		const QPixmap pixmap = painterObj.mBigPix.scaled(imageRect.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
		painter.drawPixmap(imageRect, pixmap);
		if (!painterObj.isEnabled) {
			painter.setBrush(QColor(10, 10, 10, 50));
			painter.drawEllipse(imageRect);
		}
		painter.restore();
	}
	if (!painterObj.mSmallPix.isNull()) {
		const QSize pixmapSize = painterObj.mSmallPix.size();
		const QRect badgeRect(imageRect.bottomRight() - QPoint(pixmapSize.width() - 6 * static_cast<int>(painterObj.dpi), pixmapSize.height()), pixmapSize);
		const QPixmap pixmap = painterObj.mSmallPix.scaled(badgeRect.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
		painter.drawPixmap(badgeRect, pixmap);
		if (!painterObj.isEnabled) {
			painter.setBrush(QColor(10, 10, 10, 50));
			painter.drawEllipse(badgeRect);
		}
	}
}
