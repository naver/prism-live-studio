/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — SPDefaultImageWidget
 *
 * Reusable default-image view. The image is centered and scaled to fit the
 * widget while preserving its aspect ratio.
 */

#pragma once

#include "source-property-export.h"

#include <QWidget>

class QLabel;
class QResizeEvent;
class QSvgRenderer;

class LIBSOURCE_PROPERTY_API SPDefaultImageWidget : public QWidget {
public:
	explicit SPDefaultImageWidget(QWidget *parent = nullptr);

	// Radius is expressed in logical pixels. Values <= 0 disable rounding.
	void setCornerRadius(int radius);

	QSize sizeHint() const override;

protected:
	void resizeEvent(QResizeEvent *event) override;

private:
	void reloadImage();
	void updateImage();

	QLabel *m_imageLabel = nullptr;
	QSvgRenderer *m_svgRenderer = nullptr;
	int m_cornerRadius = 0;
};
