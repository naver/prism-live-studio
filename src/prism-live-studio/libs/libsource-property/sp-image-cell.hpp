/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — SPImageCell
 *
 * Checkable rounded image cell for an image-group picker (e.g. the audio visualizer's
 * gradient colour blocks), ported from the original PLSPropertiesView BorderImageButton
 * (imageGroupBtn[type=GRADIENT_COLOR]). Custom-painted: the art is scaled to fill and
 * clipped to a rounded rect, then a 2px frame (dark, accent-yellow when checked) is drawn
 * on top along the same rounded rect — so the frame hugs the art and the four corners stay
 * clean regardless of any transparent rim in the source image. Add cells to an exclusive
 * QButtonGroup for single-select behaviour.
 */

#pragma once

#include "source-property-export.h"

#include <QPixmap>
#include <QSize>
#include <QToolButton>

class LIBSOURCE_PROPERTY_API SPImageCell : public QToolButton {
	Q_OBJECT
public:
	explicit SPImageCell(const QSize &cellSize, QWidget *parent = nullptr);

	// Absolute or resource path to the cell art (loaded as a QPixmap).
	void setImage(const QString &imagePath);

protected:
	void paintEvent(QPaintEvent *event) override;

private:
	QPixmap m_pixmap;
};
