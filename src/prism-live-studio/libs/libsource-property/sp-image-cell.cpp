/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "sp-image-cell.hpp"

#include <libprism.h>

#include <QColor>
#include <QPainter>
#include <QPen>

#include <cstring>

#include <liblog.h>

namespace {
constexpr qreal kRadius = 3.0;
constexpr int kFrameWidth = 2;

QColor themeColor(const char *name, const QColor &fallback)
{
	static bool logged = false;
	auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
	const QColor color = theme ? theme->color(QString::fromLatin1(name)) : QColor();
	if (!logged && std::strcmp(name, "--primary_lighter") == 0) {
		const QByteArray apiColor = color.isValid() ? color.name(QColor::HexRgb).toUtf8() : QByteArrayLiteral("<invalid>");
		const QByteArray fallbackColor = fallback.name(QColor::HexRgb).toUtf8();
		PLS_INFO("theme-probe", "marker=theme-color-probe module=audio-visualizer variable=%s api=%d valid=%d api_color=%s fallback=%s", name,
			 theme != nullptr, color.isValid(), apiColor.constData(), fallbackColor.constData());
		logged = true;
	}
	if (color.isValid())
		return color;
	return fallback;
}
}

SPImageCell::SPImageCell(const QSize &cellSize, QWidget *parent) : QToolButton(parent)
{
	setCheckable(true);
	setCursor(Qt::PointingHandCursor);
	setObjectName(QStringLiteral("spImageCell"));
	setFixedSize(cellSize);
	// QToolButton, not QPushButton: dodges the host theme's heavy QPushButton frame/margins.
}

void SPImageCell::setImage(const QString &imagePath)
{
	m_pixmap.load(imagePath);
	update();
}

void SPImageCell::paintEvent(QPaintEvent *)
{
	QPainter painter(this);
	painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);

	// The art fills the whole cell (pick a cell size matching the art's aspect ratio so nothing
	// distorts — e.g. 380x160 thumbnails in a 95x40 cell); its baked-in white edge stroke and
	// rounded corners are the unselected look, as in the original picker.
	if (!m_pixmap.isNull())
		painter.drawPixmap(rect(), m_pixmap);

	// Selection: the themed 2px frame is drawn on top of the art's edge (overlapping it, no
	// gap), matching the original image-group's checked style.
	if (isChecked()) {
		QPen pen(themeColor("--primary_lighter", QColor(0xef, 0xfc, 0x35)));
		pen.setWidth(kFrameWidth);
		painter.setPen(pen);
		painter.setBrush(Qt::NoBrush);
		const qreal half = kFrameWidth / 2.0;
		painter.drawRoundedRect(QRectF(rect()).adjusted(half, half, -half, -half), kRadius, kRadius);
	}
}
