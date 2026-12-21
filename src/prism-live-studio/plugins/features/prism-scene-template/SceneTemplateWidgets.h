/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once
#include <QColor>
#include <QFrame>
#include <QLabel>
#include <QImage>
#include <QPixmap>
#include <QPushButton>
#include <memory>

#include "SceneTemplateModel.h"
#include "SceneTemplateHelpers.h"
#include <PLSLoadingAnimation.h>

QT_BEGIN_NAMESPACE
namespace Ui {
class SceneTemplateBorderLabel;
class SceneTemplateReturnButton;
class SceneInstallButton;
class SceneTemplateImageView;
}
QT_END_NAMESPACE

// Port of PLSSceneTemplateBorderLabel. Displays the AI badge over the image.
class SceneTemplateBorderLabel : public QLabel {
	Q_OBJECT

public:
	explicit SceneTemplateBorderLabel(QWidget *parent = nullptr);
	~SceneTemplateBorderLabel() override;

	void setHasBorder(bool hasBorder);
	void setVideoBadgeVisible(bool visible);

	void showAIBadge(const QPixmap &pixmap, bool bLongAIBadge);

protected:
	// Selected-border is painted directly here (drawn on top, after the base class paints any
	// pixmap) rather than via a QSS `[hasBorder=...]` attribute selector: for instances that also
	// carry a full-size setScaledContents() pixmap (SceneTemplateImageView's imageLabel), the
	// pixmap paints over the widget's border-reserved area, hiding a stylesheet-drawn border. A
	// border painted after the pixmap in paintEvent() can't be covered by it.
	void paintEvent(QPaintEvent *event) override;

private:
	Ui::SceneTemplateBorderLabel *ui;
	bool m_hasBorder = false;
	bool m_videoBadgeVisible = false;
};

// Port of PLSSceneTemplateReturnButton: a clickable frame that acts as a back button on the detail page.
class SceneTemplateReturnButton : public QFrame {
	Q_OBJECT

public:
	explicit SceneTemplateReturnButton(QWidget *parent = nullptr);
	~SceneTemplateReturnButton() override;

signals:
	void clicked();

protected:
	void enterEvent(QEnterEvent *event) override;
	void leaveEvent(QEvent *event) override;
	void mousePressEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;

private:
	void refreshTheme(bool darkTheme);
	void updateAppearance();
	// Drives the return button's frame-state selectors in SceneTemplateContainer.css.
	void setStatus(const char *status);

	Ui::SceneTemplateReturnButton *ui;
	bool m_isLightTheme = false;
	QColor m_textColor = QColor(Qt::white);
};

// Port of PLSSceneInstallButton: install button that shows "Installing..." state while install is in progress.
class SceneInstallButton : public QPushButton {
	Q_OBJECT

public:
	explicit SceneInstallButton(QWidget *parent = nullptr);
	~SceneInstallButton() override;

	// Returns false when already installing or within the throttle window.
	bool startInstall();
	void endInstall();
	void setEnableState(bool enable);

private:
	void showLoading();
	void hideLoading();

private:
	Ui::SceneInstallButton *ui;
	bool m_installing = false;
	std::unique_ptr<PLSLoadingAnimation> m_loadingHelper;
};

// Port of PLSSceneTemplateImageView: displays a scene thumbnail with an optional AI badge.
class SceneTemplateImageView : public SceneTemplateContentView {
	Q_OBJECT

public:
	explicit SceneTemplateImageView(QWidget *parent = nullptr);
	~SceneTemplateImageView() override;

	static void shutdownImageDecodePool();

	void updateImagePath(const QString &path);
	void setHasBorder(bool hasBorder);
	void setVideoBadgeVisible(bool visible);
	const QString &imagePath() const;

	void showAIBadge(const QPixmap &pixmap, bool bLongAIBadge);

signals:
	void clicked(SceneTemplateImageView *imageView);
	void imageLoadCompleted(const QString &path, bool success);

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	void loadImagePixel();
	void scaleImageInBackground(const QString &path);
	void displayImage();

	Ui::SceneTemplateImageView *ui;
	QString m_path;
	QImage m_sourceImage;
	QPixmap m_imagePix;
	quint64 m_imageScaleGeneration = 0;
	bool m_imageLoading = false;
};
