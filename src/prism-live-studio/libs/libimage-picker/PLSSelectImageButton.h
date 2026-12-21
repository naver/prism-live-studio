/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include "image-picker-export.h"

#include <QLabel>
#include <QSet>

namespace Ui {
class PLSSelectImageButton;
}

class LIBIMAGE_PICKER_API PLSSelectImageButton : public QLabel {
	Q_OBJECT
	Q_PROPERTY(QString lang READ getLanguage)

public:
	explicit PLSSelectImageButton(QWidget *parent = nullptr);
	~PLSSelectImageButton() override;

	QString getLanguage() const;
	QString getImagePath() const;
	void setImagePath(const QString &imagePath);
	void setPixmap(const QPixmap &pixmap, const QSize &size = {});
	QPixmap getOriginalPixmap() const { return m_originalPixmap; }
	void setButtonEnabled(bool enabled);
	void setImageSize(const QSize &imageSize);
	void setJPGImageMaxKB(int maxKB) { m_jpgMaxKB = maxKB; }
	void mouseEnter();
	void mouseLeave();
	void setIsIgnoreMinSize(bool ignore) { m_ignoreMinSize = ignore; }
	void setTipLabelString(const QString &tipLabel);
	void setShowDeleteBtn(bool showDeleteButton) { m_showDeleteButton = showDeleteButton; }

signals:
	void takeButtonClicked();
	void selectButtonClicked();
	void deleteButtonClicked();
	void imageSelected(const QString &imageFilePath);
	void imageErrorChanged(const QString &errorMessage);

protected:
	bool event(QEvent *event) override;

private slots:
	void on_takeButton_clicked();
	void on_selectButton_clicked();
	void on_deleteButton_clicked();

private:
	static constexpr int MIN_PHOTO_WIDTH = 440;
	static constexpr int MIN_PHOTO_HEIGHT = 245;
	static constexpr int MAX_PHOTO_WIDTH = 3840;
	static constexpr int MAX_PHOTO_HEIGHT = 2160;

	void setRemoveRetainSizeWhenHidden(QWidget *widget) const;
	void setMaskBgWidgetVisible(bool visible);
	void updateActionButtonHeights();
	bool saveCroppedImage(QPixmap &croppedImage, QString &croppedImageFile);
	void removeOwnedFile(const QString &path);

	Ui::PLSSelectImageButton *ui = nullptr;
	QLabel *m_icon = nullptr;
	QLabel *m_tipLabel = nullptr;
	bool m_mouseHover = false;
	QString m_imagePath;
	QSize m_imageSize{MIN_PHOTO_WIDTH, MIN_PHOTO_HEIGHT};
	QPixmap m_originalPixmap;
	bool m_ignoreMinSize = false;
	bool m_showTipLabel = false;
	bool m_showDeleteButton = false;
	int m_jpgMaxKB = -1;
	QSet<QString> m_ownedFiles;
};
