/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "timer-display.hpp"

#include <QFontMetrics>
#include <QPainter>
#include <QTime>

QSize TimerDisplay::size(TimerMode mode) const
{
	// Keep the original template footprints so existing scene transforms still fit.
	switch (style) {
	case TimerTemplate::Basic:
		return {346, 79};
	case TimerTemplate::Round:
		return {mode == TimerMode::Current ? 374 : 318, 99};
	case TimerTemplate::Flip:
		return {mode == TimerMode::Current ? 392 : 298, 77};
	case TimerTemplate::Message:
		return {mode == TimerMode::Current ? 303 : 238, 142};
	case TimerTemplate::Digital:
		return {560, 150};
	case TimerTemplate::Seconds:
		return {318, 236};
	}
	return {};
}

static QString clockText(TimerTemplate style, TimerMode mode, std::int64_t seconds)
{
	if (mode == TimerMode::Current)
		return QTime::fromMSecsSinceStartOfDay(static_cast<int>(seconds * 1000)).toString(QStringLiteral("HH:mm:ss"));
	if (style == TimerTemplate::Seconds)
		return QString::number(seconds);

	const QChar zero = QLatin1Char('0');
	const QString minutes = QStringLiteral("%1:%2").arg(seconds / 60 % 60, 2, 10, zero).arg(seconds % 60, 2, 10, zero);
	if (style == TimerTemplate::Digital)
		return minutes;
	return QStringLiteral("%1:%2").arg(seconds / 3600, 2, 10, zero).arg(minutes);
}

static void drawText(QPainter &painter, const QRect &area, QFont font, int pixels, const QString &text)
{
	pixels = std::clamp(pixels * font.pointSize() / 48, 1, area.height());
	font.setPixelSize(pixels);
	const int width = QFontMetrics(font).horizontalAdvance(text);
	if (width > area.width())
		font.setPixelSize(std::max(1, pixels * area.width() / width));
	painter.setFont(font);
	painter.drawText(area, Qt::AlignCenter | Qt::TextSingleLine, text);
}

QImage TimerDisplay::paint(TimerMode mode, TimerState state, std::int64_t seconds) const
{
	QImage image(size(mode), QImage::Format_RGBA8888_Premultiplied);
	image.fill(Qt::transparent);
	QPainter painter(&image);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.setOpacity(opacity);
	const QRect area = image.rect().adjusted(4, 4, -4, -4);
	painter.setPen(Qt::NoPen);
	painter.setBrush(background);
	const int radius = style == TimerTemplate::Round ? area.height() / 2 : 7;
	painter.drawRoundedRect(area, radius, radius);
	painter.setPen(foreground);

	QRect digits = area.adjusted(6, 0, -6, 0);
	if (style == TimerTemplate::Message) {
		QRect title = digits;
		title.setHeight(area.height() / 3);
		drawText(painter, title, font, title.height() * 2 / 3, state == TimerState::Finished ? endCaption : caption);
		digits.setTop(title.bottom() + 1);
	}
	drawText(painter, digits, font, digits.height() * 3 / 4, clockText(style, mode, seconds));
	return image;
}
