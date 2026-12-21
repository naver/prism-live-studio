/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSSelectImageButton.h"

#include "PLSCropImage.h"
#include "PLSTakeCameraSnapshot.h"
#include "image-picker-resource.h"
#include "ui_PLSSelectImageButton.h"

#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLocale>
#include <QList>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QResizeEvent>
#include <QSizePolicy>
#include <QStandardPaths>
#include <QUuid>
#include <QVBoxLayout>

#include <libprism.h>

namespace {
QString &imageDirectory()
{
	static QString directory = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
	return directory;
}

void setImageDirectory(const QString &directory)
{
	imageDirectory() = directory;
}

void showImageError(QWidget *parent, const QString &message)
{
	pls_alert_view(parent, imagePickerText("Alert.Title"), message, {{QDialogButtonBox::Ok, QObject::tr("OK")}}, QDialogButtonBox::Ok);
}

QString temporaryImagePath()
{
	QDir directory(QDir::tempPath());
	directory.mkpath(QStringLiteral("prism-image-picker/cropped-images"));
	directory.cd(QStringLiteral("prism-image-picker"));
	directory.cd(QStringLiteral("cropped-images"));
	return directory.filePath(QStringLiteral("cropped-%1.jpg").arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
}

void initializeButton(QPushButton *button)
{
	auto policy = button->sizePolicy();
	policy.setVerticalPolicy(QSizePolicy::Expanding);
	button->setSizePolicy(policy);

	auto *layout = new QHBoxLayout(button);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);
	auto *icon = new QLabel(button);
	icon->setObjectName(QStringLiteral("icon"));
	icon->setAttribute(Qt::WA_TransparentForMouseEvents);
	auto *text = new QLabel(button->text(), button);
	text->setObjectName(QStringLiteral("text"));
	text->setAttribute(Qt::WA_TransparentForMouseEvents);
	layout->addStretch();
	layout->addWidget(icon, 0, Qt::AlignVCenter);
	layout->addSpacing(4);
	layout->addWidget(text, 0, Qt::AlignVCenter);
	layout->addStretch();
	button->setText({});
}
}

PLSSelectImageButton::PLSSelectImageButton(QWidget *parent) : QLabel(parent)
{
	ui = new Ui::PLSSelectImageButton;
	ui->setupUi(this);
	setWindowTitle(imagePickerText("SelectImageButton.Select"));
	ui->takeButton->setText(imagePickerText("SelectImageButton.Take"));
	ui->selectButton->setText(imagePickerText("SelectImageButton.Select"));
	ui->deleteButton->setText(tr("Clear"));
	imagePickerUseCss(this, QStringLiteral("PLSSelectImageButton"));

	setAttribute(Qt::WA_Hover);
	setAttribute(Qt::WA_TranslucentBackground);
	initializeButton(ui->takeButton);
	initializeButton(ui->selectButton);
	initializeButton(ui->deleteButton);
	pls_flush_style(ui->selectButton, "isBottom", true);

	auto *imageLayout = new QVBoxLayout(ui->imageLabel);
	imageLayout->setSpacing(0);
	m_icon = new QLabel(ui->imageLabel);
	m_icon->setObjectName(QStringLiteral("icon"));
	m_icon->setAttribute(Qt::WA_TransparentForMouseEvents);
	imageLayout->addWidget(m_icon, 0, Qt::AlignHCenter | Qt::AlignVCenter);

	m_tipLabel = new QLabel(ui->imageLabel);
	m_tipLabel->setObjectName(QStringLiteral("tipLabel"));
	m_tipLabel->hide();
	imageLayout->addWidget(m_tipLabel, 0, Qt::AlignHCenter | Qt::AlignTop);

	setScaledContents(true);
	setMouseTracking(true);
	ui->takeButton->setMouseTracking(true);
	ui->selectButton->setMouseTracking(true);
	ui->deleteButton->setMouseTracking(true);
	setMaskBgWidgetVisible(false);
	setRemoveRetainSizeWhenHidden(ui->maskBgWidget);
	setRemoveRetainSizeWhenHidden(ui->imageLabel);
}

PLSSelectImageButton::~PLSSelectImageButton()
{
	for (const auto &path : m_ownedFiles)
		QFile::remove(path);
	delete ui;
}

QString PLSSelectImageButton::getLanguage() const
{
	return QLocale().name().replace(QLatin1Char('_'), QLatin1Char('-'));
}

QString PLSSelectImageButton::getImagePath() const
{
	return m_imagePath;
}

void PLSSelectImageButton::setImagePath(const QString &imagePath)
{
	if (m_imagePath != imagePath)
		removeOwnedFile(m_imagePath);
	m_imagePath = imagePath;

	if (!m_imagePath.isEmpty() && QFile::exists(m_imagePath)) {
		setPixmap(QPixmap(m_imagePath));
		return;
	}

	setPixmap({});
	m_icon->show();
	m_tipLabel->setVisible(m_icon->isVisible() && m_showTipLabel);
}

void PLSSelectImageButton::setPixmap(const QPixmap &pixmap, const QSize &size)
{
	m_originalPixmap = pixmap;
	const QSize showSize = size.isValid() ? size : this->size();
	if (pixmap.isNull() || pixmap.size().isEmpty() || showSize.isEmpty()) {
		ui->imageLabel->setPixmap(pixmap);
		m_icon->show();
		m_tipLabel->setVisible(m_icon->isVisible() && m_showTipLabel);
		return;
	}

	const QPixmap scaled = pixmap.scaled(showSize, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
	const QPixmap cropped = scaled.copy(QRect(QPoint((scaled.width() - showSize.width()) / 2, (scaled.height() - showSize.height()) / 2), showSize));
	QPixmap rounded(cropped.size());
	rounded.fill(Qt::transparent);
	QPainter painter(&rounded);
	painter.setRenderHint(QPainter::Antialiasing);
	painter.setRenderHint(QPainter::SmoothPixmapTransform);
	painter.setOpacity(property("ignoreHover").toBool() ? 0.5 : 1.0);
	QPainterPath path;
	path.addRoundedRect(rounded.rect(), 4, 4);
	painter.setClipPath(path);
	painter.drawPixmap(rounded.rect(), cropped);
	painter.end();
	ui->imageLabel->setPixmap(rounded);
	m_icon->hide();
	m_tipLabel->setVisible(false);
}

void PLSSelectImageButton::setButtonEnabled(bool enabled)
{
	m_icon->setEnabled(enabled);
	ui->takeButton->setEnabled(enabled);
	ui->selectButton->setEnabled(enabled);
	ui->deleteButton->setEnabled(enabled);
	pls_flush_style(m_icon);
}

void PLSSelectImageButton::setImageSize(const QSize &imageSize)
{
	m_imageSize = imageSize;
}

void PLSSelectImageButton::mouseEnter()
{
	if (property("ignoreHover").toBool() || m_mouseHover)
		return;
	m_mouseHover = true;
	setMaskBgWidgetVisible(m_icon->isEnabled());
	ui->imageLabel->setVisible(!ui->maskBgWidget->isVisible());
	m_tipLabel->setVisible(m_icon->isVisible() && m_showTipLabel);
}

void PLSSelectImageButton::mouseLeave()
{
	if (!m_mouseHover)
		return;
	m_mouseHover = false;
	setMaskBgWidgetVisible(false);
	ui->imageLabel->setVisible(true);
	m_tipLabel->setVisible(m_icon->isVisible() && m_showTipLabel);
}

void PLSSelectImageButton::on_takeButton_clicked()
{
	mouseLeave();
	emit takeButtonClicked();
	setFocus();

	QString camera;
	PLSTakeCameraSnapshot snapshot(camera, topLevelWidget());
	for (;;) {
		const QPixmap snapshotImage = snapshot.getSnapshot(PLSTakeCameraSnapshot::Hide);
		if (snapshotImage.isNull())
			return;

		QPixmap croppedImage;
		const int result = PLSCropImage::cropImage(croppedImage, snapshotImage, m_imageSize, PLSCropImage::Back | PLSCropImage::Ok, this);
		if (result == PLSCropImage::Back)
			continue;
		if (result != PLSCropImage::Ok || croppedImage.isNull())
			return;

		QString croppedPath;
		if (!saveCroppedImage(croppedImage, croppedPath))
			return;
		setImagePath(croppedPath);
		m_ownedFiles.insert(croppedPath);
		emit imageErrorChanged(QString());
		emit imageSelected(croppedPath);
		return;
	}
}

void PLSSelectImageButton::on_selectButton_clicked()
{
	mouseLeave();
	emit selectButtonClicked();
	setFocus();

	const QString filter = QStringLiteral("Image Files") + QStringLiteral(" (*.jpg *.jpeg *.bmp *.png)");
	const QString imageFilePath = QFileDialog::getOpenFileName(window(), imagePickerText("SelectImageButton.Select"), imageDirectory(), filter);
	if (imageFilePath.isEmpty())
		return;
	setImageDirectory(QFileInfo(imageFilePath).absolutePath());

	QPixmap originalImage(imageFilePath);
	if (originalImage.isNull()) {
		showImageError(window(), imagePickerText("SelectImage.Alert.Message.ErrorPhoto"));
		return;
	}
	if (!m_ignoreMinSize && (originalImage.width() < m_imageSize.width() || originalImage.height() < m_imageSize.height())) {
		showImageError(window(), imagePickerText("SelectImage.Alert.Message.PhotoTooSmall").arg(m_imageSize.width()).arg(m_imageSize.height()));
		return;
	}
	if (originalImage.width() * qint64(originalImage.height()) > MAX_PHOTO_WIDTH * qint64(MAX_PHOTO_HEIGHT)) {
		showImageError(window(), imagePickerText("SelectImage.Alert.Message.PhotoTooLarge"));
		return;
	}

	QPixmap croppedImage;
	if (PLSCropImage::cropImage(croppedImage, originalImage, m_imageSize, PLSCropImage::Ok | PLSCropImage::Cancel, this) != PLSCropImage::Ok || croppedImage.isNull()) {
		return;
	}

	QString croppedPath;
	if (!saveCroppedImage(croppedImage, croppedPath))
		return;
	setImagePath(croppedPath);
	m_ownedFiles.insert(croppedPath);
	emit imageErrorChanged(QString());
	emit imageSelected(croppedPath);
}

bool PLSSelectImageButton::saveCroppedImage(QPixmap &croppedImage, QString &croppedImageFile)
{
	croppedImageFile = temporaryImagePath();
	const int minimumQuality = m_jpgMaxKB < 0 ? 90 : 0;
	for (int quality = 100; quality >= minimumQuality; quality -= 10) {
		if (!croppedImage.save(croppedImageFile, "JPG", quality))
			continue;
		if (m_jpgMaxKB < 0 || QFileInfo(croppedImageFile).size() <= qint64(m_jpgMaxKB) * 1024) {
			croppedImage = QPixmap(croppedImageFile);
			return true;
		}
	}

	QFile::remove(croppedImageFile);
	showImageError(window(), imagePickerText("LiveInfo.live.error.set_photo_error"));
	croppedImageFile.clear();
	return false;
}

void PLSSelectImageButton::on_deleteButton_clicked()
{
	mouseLeave();
	emit deleteButtonClicked();
	setFocus();
	setImagePath({});
	emit imageErrorChanged(QString());
}

bool PLSSelectImageButton::event(QEvent *event)
{
	switch (event->type()) {
	case QEvent::HoverEnter:
		mouseEnter();
		break;
	case QEvent::HoverLeave:
		mouseLeave();
		break;
	case QEvent::Resize:
		if (!m_originalPixmap.isNull())
			setPixmap(m_originalPixmap, static_cast<QResizeEvent *>(event)->size());
		if (ui->maskBgWidget->isVisible())
			updateActionButtonHeights();
		break;
	case QEvent::Show:
		if (m_icon && m_tipLabel) {
			if (auto *layout = ui->imageLabel->layout()) {
				layout->invalidate();
				layout->activate();
			}
			m_tipLabel->setVisible(m_icon->isVisible() && m_showTipLabel);
			ui->imageLabel->update();
		}
		break;
	default:
		break;
	}
	return QLabel::event(event);
}

void PLSSelectImageButton::setRemoveRetainSizeWhenHidden(QWidget *widget) const
{
	auto policy = widget->sizePolicy();
	policy.setRetainSizeWhenHidden(false);
	widget->setSizePolicy(policy);
}

void PLSSelectImageButton::setTipLabelString(const QString &tipLabel)
{
	m_showTipLabel = !tipLabel.isEmpty();
	m_tipLabel->setText(tipLabel);
	auto *layout = ui->imageLabel->layout();
	auto margins = layout->contentsMargins();
	margins.setTop(25);
	layout->setContentsMargins(margins);
	layout->setAlignment(m_icon, Qt::AlignHCenter | (m_showTipLabel ? Qt::AlignBottom : Qt::AlignVCenter));
	m_tipLabel->setVisible(m_showTipLabel && m_icon->isVisible());
}

void PLSSelectImageButton::setMaskBgWidgetVisible(bool visible)
{
	if (visible) {
		const bool showDelete = m_showDeleteButton && !m_imagePath.isEmpty();
		ui->deleteButton->setVisible(showDelete);
		pls_flush_style(ui->selectButton, "isBottom", !showDelete);
	}
	ui->maskBgWidget->setVisible(visible);
	if (visible)
		updateActionButtonHeights();
}

void PLSSelectImageButton::updateActionButtonHeights()
{
	QList<QPushButton *> visibleButtons;
	for (auto *button : {ui->takeButton, ui->selectButton, ui->deleteButton}) {
		if (!button->isHidden())
			visibleButtons.push_back(button);
	}
	if (visibleButtons.isEmpty() || height() <= 0)
		return;

	int remainingHeight = height();
	int remainingButtons = visibleButtons.size();
	for (auto *button : visibleButtons) {
		const int buttonHeight = remainingHeight / remainingButtons;
		button->setFixedHeight(buttonHeight);
		remainingHeight -= buttonHeight;
		--remainingButtons;
	}
}

void PLSSelectImageButton::removeOwnedFile(const QString &path)
{
	if (m_ownedFiles.remove(path))
		QFile::remove(path);
}
