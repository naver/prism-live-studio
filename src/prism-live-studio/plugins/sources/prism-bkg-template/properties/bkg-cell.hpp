/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include "../bkg-catalog.hpp"

#include <QAbstractButton>
#include <QIcon>
#include <QPixmap>
#include <QRect>

class QResizeEvent;
class SPLoadingOverlay;

class BackgroundTemplateCell : public QAbstractButton {
	Q_OBJECT
public:
	explicit BackgroundTemplateCell(const BackgroundTemplateItem &item, QWidget *parent = nullptr);
	void setThumbnailImage(const QImage &image);
	void setLoading(bool loading);

	QString itemId() const { return m_item.itemId; }
	const BackgroundTemplateItem &item() const { return m_item; }

signals:
	void deleteClicked(const QString &itemId);

protected:
	void paintEvent(QPaintEvent *event) override;
	void enterEvent(QEnterEvent *event) override;
	void leaveEvent(QEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void mousePressEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;

private:
	// Top-right hit/paint rect for the delete "X". Painted directly (not a child
	// QPushButton) so the shared Components.css QPushButton base cannot stretch it.
	QRect deleteRect() const;
	void updateDefaultImageWidget();

	BackgroundTemplateItem m_item;
	QPixmap m_thumbnail;
	class SPDefaultImageWidget *m_defaultImageWidget = nullptr;
	SPLoadingOverlay *m_loadingOverlay = nullptr;
	QIcon m_deleteNormalIcon;
	QIcon m_deleteOverIcon;
	bool m_hovered = false;
	bool m_deleteHot = false;
	bool m_pressOnDelete = false;
	bool m_loadingState = false;
};
