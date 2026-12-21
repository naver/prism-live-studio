/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "bkg-cell.hpp"

#include <sp-default-image-widget.hpp>
#include <sp-loading-overlay.hpp>

#include <libprism.h>

#include <QEnterEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QResizeEvent>

namespace {
constexpr int kRadius = 3;
constexpr int kBadgeSize = 22;
constexpr int kBadgeInset = 5;
constexpr int kDeleteSize = 16;
// Margins from the cell's top-right corner for the delete "X" badge.
constexpr int kDeleteInsetX = 4;
constexpr int kDeleteInsetY = 4;

QColor themeColor(const char *name, const QColor &fallback)
{
	const auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
	const QColor color = theme ? theme->color(QString::fromLatin1(name)) : QColor();
	return color.isValid() ? color : fallback;
}
}

BackgroundTemplateCell::BackgroundTemplateCell(const BackgroundTemplateItem &item, QWidget *parent) : QAbstractButton(parent), m_item(item)
{
	setObjectName(QStringLiteral("bkgTemplateCell"));
	setCheckable(true);
	setCursor(Qt::PointingHandCursor);
	m_defaultImageWidget = new SPDefaultImageWidget(this);
	m_defaultImageWidget->setAttribute(Qt::WA_TransparentForMouseEvents);
	m_defaultImageWidget->setCornerRadius(kRadius);
	m_defaultImageWidget->hide();
	m_loadingOverlay = new SPLoadingOverlay(this, 24, false, false);
	m_loadingOverlay->setAttribute(Qt::WA_TransparentForMouseEvents);
	m_loadingOverlay->hide();

	if (!item.thumbnailImage.isNull()) {
		m_thumbnail = QPixmap::fromImage(item.thumbnailImage);
	}
	updateDefaultImageWidget();

	if (item.canDelete) {
		// Mouse tracking so the badge can switch to its "over" icon when the cursor
		// is on the X (without a button press).
		setMouseTracking(true);
		m_deleteNormalIcon = QIcon(QStringLiteral("prism-bkg-template:images/virtual/btn-vbg-my-delete-normal.svg"));
		m_deleteOverIcon = QIcon(QStringLiteral("prism-bkg-template:images/virtual/btn-vbg-my-delete-over.svg"));
	}
}

void BackgroundTemplateCell::setThumbnailImage(const QImage &image)
{
	if (image.isNull()) {
		return;
	}
	m_thumbnail = QPixmap::fromImage(image);
	updateDefaultImageWidget();
	update();
}

void BackgroundTemplateCell::setLoading(bool loading)
{
	if (m_loadingState == loading) {
		return;
	}
	m_loadingState = loading;
	setEnabled(!loading);
	updateDefaultImageWidget();
	if (m_loadingOverlay) {
		if (loading) {
			m_loadingOverlay->show();
			m_loadingOverlay->raise();
			m_loadingOverlay->startLoading();
		} else {
			m_loadingOverlay->stopLoading();
			m_loadingOverlay->hide();
		}
	}
	update();
}

void BackgroundTemplateCell::resizeEvent(QResizeEvent *event)
{
	QAbstractButton::resizeEvent(event);
	updateDefaultImageWidget();
}

void BackgroundTemplateCell::updateDefaultImageWidget()
{
	if (!m_defaultImageWidget) {
		return;
	}
	const QRect area = rect().adjusted(1, 1, -1, -1);
	m_defaultImageWidget->setGeometry(area);
	m_defaultImageWidget->setVisible(!m_loadingState && m_thumbnail.isNull());
	if (m_loadingOverlay) {
		m_loadingOverlay->setGeometry(area);
	}
}

QRect BackgroundTemplateCell::deleteRect() const
{
	return QRect(width() - kDeleteSize - kDeleteInsetX, kDeleteInsetY, kDeleteSize, kDeleteSize);
}

void BackgroundTemplateCell::enterEvent(QEnterEvent *event)
{
	QAbstractButton::enterEvent(event);
	if (m_item.canDelete && !m_hovered) {
		m_hovered = true;
		update();
	}
}

void BackgroundTemplateCell::leaveEvent(QEvent *event)
{
	QAbstractButton::leaveEvent(event);
	if (m_hovered || m_deleteHot) {
		m_hovered = false;
		m_deleteHot = false;
		update();
	}
}

void BackgroundTemplateCell::mouseMoveEvent(QMouseEvent *event)
{
	if (m_item.canDelete) {
		const bool hot = deleteRect().contains(event->pos());
		if (hot != m_deleteHot) {
			m_deleteHot = hot;
			update();
		}
	}
	QAbstractButton::mouseMoveEvent(event);
}

void BackgroundTemplateCell::mousePressEvent(QMouseEvent *event)
{
	// A press on the delete badge must not select/toggle the cell, so consume it
	// here and act on release (matching a normal button click).
	if (m_item.canDelete && event->button() == Qt::LeftButton && deleteRect().contains(event->pos())) {
		m_pressOnDelete = true;
		event->accept();
		return;
	}
	QAbstractButton::mousePressEvent(event);
}

void BackgroundTemplateCell::mouseReleaseEvent(QMouseEvent *event)
{
	if (m_pressOnDelete) {
		m_pressOnDelete = false;
		if (deleteRect().contains(event->pos())) {
			emit deleteClicked(m_item.itemId);
		}
		event->accept();
		return;
	}
	QAbstractButton::mouseReleaseEvent(event);
}

void BackgroundTemplateCell::paintEvent(QPaintEvent *)
{
	QPainter painter(this);
	painter.setRenderHint(QPainter::Antialiasing, true);
	painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

	const QRectF area = rect().adjusted(1, 1, -1, -1);
	QPainterPath clip;
	clip.addRoundedRect(area, kRadius, kRadius);

	if (!m_thumbnail.isNull()) {
		painter.save();
		painter.setClipPath(clip);
		const QSize scaled = m_thumbnail.size().scaled(area.size().toSize(), Qt::KeepAspectRatioByExpanding);
		QRectF target(QPointF(0, 0), QSizeF(scaled));
		target.moveCenter(area.center());
		painter.drawPixmap(target, m_thumbnail, m_thumbnail.rect());
		painter.restore();
	} else {
		painter.fillPath(clip, QColor(0, 0, 0, 60));
	}

	if (m_item.isMotion()) {
		const QRectF badge(area.left() + kBadgeInset, area.bottom() - kBadgeInset - kBadgeSize, kBadgeSize, kBadgeSize);
		painter.setPen(Qt::NoPen);
		painter.setBrush(QColor(0, 0, 0, 140));
		painter.drawEllipse(badge);
		QPainterPath triangle;
		const QPointF c = badge.center();
		const qreal s = kBadgeSize * 0.22;
		triangle.moveTo(c.x() - s * 0.7, c.y() - s);
		triangle.lineTo(c.x() - s * 0.7, c.y() + s);
		triangle.lineTo(c.x() + s, c.y());
		triangle.closeSubpath();
		painter.setBrush(Qt::white);
		painter.drawPath(triangle);
	}

	if (isChecked()) {
		painter.setBrush(Qt::NoBrush);
		const QPen pen(themeColor("--primary_lighter", QColor(0xef, 0xfc, 0x35)), 2);
		painter.setPen(pen);
		painter.drawRoundedRect(area, kRadius, kRadius);
	}

	// Delete "X" badge, painted last so it sits on top; shown only while hovered.
	if (m_item.canDelete && m_hovered) {
		const QIcon &icon = m_deleteHot ? m_deleteOverIcon : m_deleteNormalIcon;
		icon.paint(&painter, deleteRect());
	}
}
