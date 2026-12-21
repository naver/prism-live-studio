/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QDialog>
#include <QPixmap>

class QFrame;

namespace Ui {
class PLSCropImage;
}

class PLSCropImage : public QDialog {
	Q_OBJECT

public:
	enum Button { Ok = 0x1000, Cancel = 0x2000, Back = 0x4000 };

	static int cropImage(QPixmap &croppedImage, const QString &imageFilePath, const QSize &cropImageSize, int buttons, QWidget *parent = nullptr);
	static int cropImage(QPixmap &croppedImage, const QPixmap &originalImage, const QSize &cropImageSize, int buttons, QWidget *parent = nullptr);

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
	void on_slider_valueChanged(int value);
	void on_smallButton_clicked();
	void on_largeButton_clicked();
	void on_backButton_clicked();
	void on_okButton_clicked();
	void on_cancelButton_clicked();

private:
	explicit PLSCropImage(const QString &imageFilePath, const QSize &cropImageSize, QWidget *parent = nullptr);
	explicit PLSCropImage(const QPixmap &originalImage, const QSize &cropImageSize, QWidget *parent = nullptr);
	~PLSCropImage() override;

	void setButtons(int buttons);
	void handleMiddleEvent(QEvent *event);
	void handleImageEvent(QEvent *event);
	void initializeImageGeometry();

	Ui::PLSCropImage *ui = nullptr;
	QSize m_cropImageSize;
	QPixmap m_originalImage;
	QPixmap m_croppedImage;
	QWidget *m_image = nullptr;
	QFrame *m_middle = nullptr;
	bool m_draggingImage = false;
	QPoint m_dragStartPos;
	double m_minScaleFactor = 0.01;
	const double m_maxScaleFactor = 3.0;
};
