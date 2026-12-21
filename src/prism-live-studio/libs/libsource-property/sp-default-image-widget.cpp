/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "sp-default-image-widget.hpp"

#include "sp-css.hpp"

#include <EventBus.h>
#include <libprism.h>

#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QResizeEvent>
#include <QSizePolicy>
#include <QSvgRenderer>
#include <QVBoxLayout>

SPDefaultImageWidget::SPDefaultImageWidget(QWidget *parent) : QWidget(parent)
{
	setObjectName(QStringLiteral("spDefaultImageWidget"));

	m_imageLabel = new QLabel(this);
	m_imageLabel->setObjectName(QStringLiteral("spDefaultImageLabel"));
	m_imageLabel->setAlignment(Qt::AlignCenter);
	m_imageLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);

	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);
	layout->addWidget(m_imageLabel);

	m_svgRenderer = new QSvgRenderer(this);
	connect(pls_event_bus(), &pls::EventBus::themeChanged, this, [this](const QString &, bool) {
		reloadImage();
	});
	reloadImage();
}

void SPDefaultImageWidget::setCornerRadius(int radius)
{
	const int cornerRadius = qMax(0, radius);
	if (m_cornerRadius == cornerRadius)
		return;

	m_cornerRadius = cornerRadius;
	updateImage();
}

QSize SPDefaultImageWidget::sizeHint() const
{
	if (m_svgRenderer && m_svgRenderer->isValid())
		return m_svgRenderer->defaultSize();

	return QWidget::sizeHint();
}

void SPDefaultImageWidget::resizeEvent(QResizeEvent *event)
{
	QWidget::resizeEvent(event);
	updateImage();
}

void SPDefaultImageWidget::reloadImage()
{
	const QString imagePath = sp_module_file(QStringLiteral("resources/images/%1/thumb_loading.svg").arg(pls_theme_resource_dir()));
	m_svgRenderer->load(imagePath);
	updateGeometry();
	updateImage();
}

void SPDefaultImageWidget::updateImage()
{
	if (!m_imageLabel || !m_svgRenderer || !m_svgRenderer->isValid()) {
		if (m_imageLabel)
			m_imageLabel->clear();
		return;
	}

	const QSize availableSize = contentsRect().size();
	if (availableSize.isEmpty())
		return;

	const QSize imageSize = m_svgRenderer->defaultSize().scaled(availableSize, Qt::KeepAspectRatio);
	const qreal devicePixelRatio = m_imageLabel->devicePixelRatioF();
	const QSize pixelSize(qMax(1, qRound(imageSize.width() * devicePixelRatio)), qMax(1, qRound(imageSize.height() * devicePixelRatio)));

	QPixmap pixmap(pixelSize);
	pixmap.setDevicePixelRatio(devicePixelRatio);
	pixmap.fill(Qt::transparent);

	QPainter painter(&pixmap);
	painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
	if (m_cornerRadius > 0) {
		const qreal cornerRadius = qMin<qreal>(m_cornerRadius, qMin(imageSize.width(), imageSize.height()) / 2.0);
		QPainterPath clipPath;
		clipPath.addRoundedRect(QRectF(QPointF(0, 0), QSizeF(imageSize)), cornerRadius, cornerRadius);
		painter.setClipPath(clipPath);
	}
	m_svgRenderer->render(&painter, QRectF(QPointF(0, 0), QSizeF(imageSize)));
	m_imageLabel->setPixmap(pixmap);
}
