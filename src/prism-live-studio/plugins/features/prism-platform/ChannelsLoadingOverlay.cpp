/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "ChannelsLoadingOverlay.h"

#include <QEvent>
#include <QHideEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QShowEvent>

#include <PLSLoadingAnimation.h>

namespace {
constexpr int kIconSize = 32;
} // namespace

ChannelsLoadingOverlay::ChannelsLoadingOverlay(QWidget *parent) : QFrame(parent)
{
	setFocusPolicy(Qt::NoFocus);
	setFrameShape(QFrame::NoFrame);
	setAttribute(Qt::WA_StyledBackground, false);
	setAttribute(Qt::WA_NoSystemBackground, true);
	setAutoFillBackground(false);

	m_loadingAnimation = std::make_unique<PLSLoadingAnimation>(PLSLoadingAnimation::Style::White, [this](const QPixmap &pixmap) {
		m_currentPixmap = pixmap;
		if (auto *parentWidget = this->parentWidget())
			parentWidget->update(geometry());
		else
			update();
	});

	if (parent) {
		parent->installEventFilter(this);
		setGeometry(QRect(QPoint(0, 0), parent->size()));
	}
	raise();
	show();
	m_loadingAnimation->start();
}

ChannelsLoadingOverlay::~ChannelsLoadingOverlay()
{
	if (m_loadingAnimation)
		m_loadingAnimation->stop();
}

void ChannelsLoadingOverlay::showEvent(QShowEvent *event)
{
	QFrame::showEvent(event);
	if (m_loadingAnimation)
		m_loadingAnimation->start();
}

void ChannelsLoadingOverlay::hideEvent(QHideEvent *event)
{
	QFrame::hideEvent(event);
	if (m_loadingAnimation)
		m_loadingAnimation->stop();
}

void ChannelsLoadingOverlay::paintEvent(QPaintEvent *)
{
	QPainter painter(this);
	painter.setRenderHint(QPainter::RenderHint::Antialiasing);
	painter.setRenderHint(QPainter::RenderHint::SmoothPixmapTransform);

	// Semi-transparent dimming mask rgba(0, 0, 0, 0.4)
	painter.fillRect(rect(), QColor(0, 0, 0, 102));

	if (!m_currentPixmap.isNull()) {
		QRectF iconRect(0, 0, kIconSize, kIconSize);
		iconRect.moveCenter(rect().center());
		painter.drawPixmap(iconRect.toRect(), m_currentPixmap);
	}
}

bool ChannelsLoadingOverlay::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == parent() && event->type() == QEvent::Resize)
		setGeometry(QRect(QPoint(0, 0), static_cast<QResizeEvent *>(event)->size()));

	return QFrame::eventFilter(watched, event);
}
