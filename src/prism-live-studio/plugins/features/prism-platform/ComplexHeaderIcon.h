/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef COMPLEXHEADERICON_H
#define COMPLEXHEADERICON_H

#include <QLabel>
#include <QPixmap>
#include <QString>

class QPainter;
class QTimer;

class ComplexHeaderIcon : public QLabel {
	Q_OBJECT

public:
	enum class Status { Open, Closed, Live, UnexpectedEnded };

private:
	struct PaintObject {
		QSize mPixSize = QSize(30, 30);
		QSize mPlatPixSize = QSize(16, 16);
		QPixmap mBigPix;
		QPixmap mSmallPix;
		bool mUseContentsRect = false;
		bool mIconOnly = false;
		int mPadding = 6;
		QPixmap mViewPixmap;

		bool isEnabled = true;
		QRect mContentRect;
		QRect mRect;
		int width = 0;
		int height = 0;
		double dpi = 1.0;
	};

public:
	explicit ComplexHeaderIcon(QWidget *parent = nullptr);

	void setPixmaps(const QPixmap &avatar, const QPixmap &badge, const QString &platformId);
	void setStatus(Status status);
	void setLoading(bool loading);
	static void clearLoadingCache();
	Status status() const { return m_status; }
	void setIconOnly(bool iconOnly);

protected:
	void changeEvent(QEvent *event) override;
	void paintEvent(QPaintEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;

private:
	void drawStatus(QPainter &painter);
	void drawStatusContent(QPainter &painter) const;
	void updatePixmap(bool requestUpdate = true);
	QPixmap loadingPixmap(const QSize &targetSize, qreal scale, qreal deviceScale);
	static void drawOnDevice(PaintObject &painterObj);

	QPixmap m_avatar;
	QPixmap m_badge;
	QString m_platformId;
	QTimer *m_loadingTimer = nullptr;
	int m_loadingIndex = 0;
	PaintObject m_paintObj;
	Status m_status = Status::Closed;
	bool m_iconOnly = false;
	bool m_loading = false;
};

#endif // COMPLEXHEADERICON_H
