/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSCropImage.h"

#include "image-picker-resource.h"
#include "ui_PLSCropImage.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QMoveEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QWidget>

#include <libprism.h>

namespace {
constexpr double SCALE_FACTOR = 1000.0;
constexpr int LEGACY_CONTENT_WIDTH = 510;
constexpr int LEGACY_CONTENT_HEIGHT = 442;
constexpr int CROP_BUTTON_WIDTH = 25;
constexpr int CROP_BUTTON_HEIGHT = 21;

class CropImagePreview final : public QWidget {
public:
	CropImagePreview(const QPixmap &image, QWidget *parent) : QWidget(parent), m_image(image) {}

protected:
	void paintEvent(QPaintEvent *event) override
	{
		if (m_image.isNull() || width() <= 0 || height() <= 0)
			return;

		const QRectF targetRect(event->rect().intersected(rect()));
		if (targetRect.isEmpty())
			return;

		// Map only the repaint region to the original image, without allocating a full scaled pixmap.
		const qreal scaleX = m_image.width() / qreal(width());
		const qreal scaleY = m_image.height() / qreal(height());
		const QRectF sourceRect(targetRect.x() * scaleX, targetRect.y() * scaleY, targetRect.width() * scaleX, targetRect.height() * scaleY);
		QPainter painter(this);
		painter.setRenderHint(QPainter::SmoothPixmapTransform);
		painter.drawPixmap(targetRect, m_image, sourceRect);
	}

private:
	const QPixmap m_image;
};

void setTranslucent(QFrame *frame)
{
	frame->setFrameShape(QFrame::NoFrame);
	frame->setStyleSheet(QStringLiteral("background-color: rgba(0, 0, 0, 0.5)"));
	frame->setAttribute(Qt::WA_TransparentForMouseEvents, true);
}

QRect calculateImageRect(const QSize &previewSize, const QSize &imageSize, const QRect &middleRect)
{
	if (previewSize.isEmpty() || imageSize.isEmpty() || middleRect.isEmpty())
		return {};

	if (imageSize.width() * middleRect.height() < imageSize.height() * middleRect.width()) {
		const int displayHeight = qMax(qRound(imageSize.height() * double(middleRect.width()) / imageSize.width()), middleRect.height());
		return {middleRect.x(), qMin((previewSize.height() - displayHeight) / 2, middleRect.y()), middleRect.width(), displayHeight};
	}

	const int displayWidth = qMax(qRound(imageSize.width() * double(middleRect.height()) / imageSize.height()), middleRect.width());
	return {qMin((previewSize.width() - displayWidth) / 2, middleRect.x()), middleRect.y(), displayWidth, middleRect.height()};
}
}

PLSCropImage::PLSCropImage(const QString &imageFilePath, const QSize &cropImageSize, QWidget *parent) : PLSCropImage(QPixmap(imageFilePath), cropImageSize, parent) {}

PLSCropImage::PLSCropImage(const QPixmap &originalImage, const QSize &cropImageSize, QWidget *parent) : QDialog(parent), m_cropImageSize(cropImageSize), m_originalImage(originalImage)
{
	ui = new Ui::PLSCropImage;
	ui->setupUi(this);
	setWindowTitle(imagePickerText("CropImage.Title"));
	ui->backButton->setText(imagePickerText("CropImage.Back"));
	ui->okButton->setText(tr("OK"));
	ui->cancelButton->setText(tr("Cancel"));
	ui->smallButton->setFixedSize(CROP_BUTTON_WIDTH, CROP_BUTTON_HEIGHT);
	ui->largeButton->setFixedSize(CROP_BUTTON_WIDTH, CROP_BUTTON_HEIGHT);
	setFixedSize(LEGACY_CONTENT_WIDTH, LEGACY_CONTENT_HEIGHT);
	setWindowFlag(Qt::WindowContextHelpButtonHint, false);
	imagePickerUseCss(this, QStringLiteral("PLSCropImage"));

	m_image = new CropImagePreview(m_originalImage, ui->preview);
	m_image->setMouseTracking(true);
	m_image->installEventFilter(this);

	auto *left = new QFrame(ui->preview);
	auto *top = new QFrame(ui->preview);
	auto *right = new QFrame(ui->preview);
	auto *bottom = new QFrame(ui->preview);
	left->setObjectName(QStringLiteral("left"));
	top->setObjectName(QStringLiteral("top"));
	right->setObjectName(QStringLiteral("right"));
	bottom->setObjectName(QStringLiteral("bottom"));
	setTranslucent(left);
	setTranslucent(top);
	setTranslucent(right);
	setTranslucent(bottom);

	m_middle = new QFrame(ui->preview);
	m_middle->setObjectName(QStringLiteral("middle"));
	m_middle->setFixedSize(m_cropImageSize);
	ui->preview->setMinimumSize(m_cropImageSize);
	m_middle->setStyleSheet(QStringLiteral("QFrame { border: 1px solid #effc35; background-color: transparent; margin: 0; padding: 0; }"));
	m_middle->setAttribute(Qt::WA_TransparentForMouseEvents, true);
	m_middle->installEventFilter(this);

	auto *horizontal = new QHBoxLayout(ui->preview);
	horizontal->setContentsMargins(0, 0, 0, 0);
	horizontal->setSpacing(0);
	auto *vertical = new QVBoxLayout;
	vertical->setContentsMargins(0, 0, 0, 0);
	vertical->setSpacing(0);
	vertical->addWidget(top, 1);
	vertical->addWidget(m_middle);
	vertical->addWidget(bottom, 1);
	horizontal->addWidget(left, 1);
	horizontal->addLayout(vertical);
	horizontal->addWidget(right, 1);

	ui->horizontalLayout->setAlignment(ui->smallButton, Qt::AlignVCenter);
	ui->horizontalLayout->setAlignment(ui->slider, Qt::AlignVCenter);
	ui->horizontalLayout->setAlignment(ui->largeButton, Qt::AlignVCenter);
	ui->slider->installEventFilter(this);
	QTimer::singleShot(0, this, &PLSCropImage::initializeImageGeometry);
}

PLSCropImage::~PLSCropImage()
{
	delete ui;
}

void PLSCropImage::setButtons(int buttons)
{
	ui->backButton->setVisible(buttons & Back);
	ui->okButton->setVisible(buttons & Ok);
	ui->cancelButton->setVisible(buttons & Cancel);
}

int PLSCropImage::cropImage(QPixmap &croppedImage, const QString &imageFilePath, const QSize &cropImageSize, int buttons, QWidget *parent)
{
	PLSCropImage dialog(imageFilePath, cropImageSize, parent);
	dialog.setButtons(buttons);
	const int result = dialog.exec();
	if (result == Ok)
		croppedImage = dialog.m_croppedImage;
	return result;
}

int PLSCropImage::cropImage(QPixmap &croppedImage, const QPixmap &originalImage, const QSize &cropImageSize, int buttons, QWidget *parent)
{
	PLSCropImage dialog(originalImage, cropImageSize, parent);
	dialog.setButtons(buttons);
	const int result = dialog.exec();
	if (result == Ok)
		croppedImage = dialog.m_croppedImage;
	return result;
}

void PLSCropImage::initializeImageGeometry()
{
	const QRect imageRect = calculateImageRect(ui->preview->size(), m_originalImage.size(), m_middle->geometry());
	if (imageRect.isEmpty() || m_originalImage.width() <= 0)
		return;

	m_image->setGeometry(imageRect);
	m_minScaleFactor = imageRect.width() / double(m_originalImage.width());
	const double maxScaleFactor = qMax(m_maxScaleFactor, m_minScaleFactor * m_maxScaleFactor);
	const QSignalBlocker blocker(ui->slider);
	ui->slider->setRange(qRound(m_minScaleFactor * SCALE_FACTOR), qRound(maxScaleFactor * SCALE_FACTOR));
	ui->slider->setValue(qRound(m_minScaleFactor * SCALE_FACTOR));
}

void PLSCropImage::on_slider_valueChanged(int value)
{
	const QRect oldImageRect = m_image->geometry();
	const QRect middleRect = m_middle->geometry();
	if (oldImageRect.isEmpty() || middleRect.isEmpty())
		return;

	const QPoint oldCenter = m_image->mapFromParent(middleRect.center());
	const double scaleFactor = value / SCALE_FACTOR;
	QSize imageSize = m_originalImage.size() * scaleFactor;
	imageSize.setWidth(qMax(imageSize.width(), middleRect.width()));
	imageSize.setHeight(qMax(imageSize.height(), middleRect.height()));
	QRect imageRect(oldImageRect.topLeft() + oldCenter * (1 - imageSize.width() / double(oldImageRect.width())), imageSize);

	if (imageRect.left() > middleRect.left())
		imageRect.moveLeft(middleRect.left());
	if (imageRect.top() > middleRect.top())
		imageRect.moveTop(middleRect.top());
	if (imageRect.right() < middleRect.right())
		imageRect.moveRight(middleRect.right());
	if (imageRect.bottom() < middleRect.bottom())
		imageRect.moveBottom(middleRect.bottom());
	m_image->setGeometry(imageRect);
}

void PLSCropImage::on_smallButton_clicked()
{
	ui->slider->setValue(qRound(m_minScaleFactor * SCALE_FACTOR));
}

void PLSCropImage::on_largeButton_clicked()
{
	ui->slider->setValue(ui->slider->maximum());
}

void PLSCropImage::on_backButton_clicked()
{
	done(Back);
}

void PLSCropImage::on_okButton_clicked()
{
	const QRect middleRect = m_middle->geometry();
	const QRect imageRect = m_image->geometry();
	const double currentScale = ui->slider->value() / SCALE_FACTOR;
	if (currentScale <= 0.0)
		return;

	const QPoint relativeTopLeft = middleRect.topLeft() - imageRect.topLeft();
	QPoint originalTopLeft(qRound(relativeTopLeft.x() / currentScale), qRound(relativeTopLeft.y() / currentScale));
	QSize originalCropSize(qRound(middleRect.width() / currentScale), qRound(middleRect.height() / currentScale));
	originalTopLeft.setX(qMax(0, originalTopLeft.x()));
	originalTopLeft.setY(qMax(0, originalTopLeft.y()));
	originalCropSize.setWidth(qMin(originalCropSize.width(), m_originalImage.width() - originalTopLeft.x()));
	originalCropSize.setHeight(qMin(originalCropSize.height(), m_originalImage.height() - originalTopLeft.y()));

	const QRect cropRect(originalTopLeft, originalCropSize);
	if (cropRect.isValid() && !cropRect.isEmpty())
		m_croppedImage = m_originalImage.copy(cropRect).scaled(m_cropImageSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
	else
		m_croppedImage = m_image->grab(QRect(m_image->mapFromParent(middleRect.topLeft()), middleRect.size()));

	done(Ok);
}

void PLSCropImage::on_cancelButton_clicked()
{
	done(Cancel);
}

bool PLSCropImage::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == ui->slider && event->type() == QEvent::Wheel) {
		event->ignore();
		return true;
	}
	if (watched == m_middle)
		handleMiddleEvent(event);
	else if (watched == m_image)
		handleImageEvent(event);
	return QDialog::eventFilter(watched, event);
}

void PLSCropImage::handleMiddleEvent(QEvent *event)
{
	if (event->type() == QEvent::Resize || event->type() == QEvent::Move)
		initializeImageGeometry();
}

void PLSCropImage::handleImageEvent(QEvent *event)
{
	switch (event->type()) {
	case QEvent::MouseButtonPress:
		m_draggingImage = true;
		m_dragStartPos = static_cast<QMouseEvent *>(event)->globalPosition().toPoint();
		setCursor(Qt::PointingHandCursor);
		break;
	case QEvent::MouseButtonRelease:
		m_draggingImage = false;
		setCursor(Qt::ArrowCursor);
		break;
	case QEvent::MouseMove: {
		const QPoint globalPos = static_cast<QMouseEvent *>(event)->globalPosition().toPoint();
		if (m_draggingImage && globalPos != m_dragStartPos) {
			const QPoint newPos = m_image->pos() + globalPos - m_dragStartPos;
			if (QRect(newPos, m_image->size()).contains(m_middle->geometry()))
				m_image->move(newPos);
			m_dragStartPos = globalPos;
		}
		break;
	}
	default:
		break;
	}
}
