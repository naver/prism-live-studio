/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QDialog>
#include <QPixmap>
#include <QPointer>

#include "SceneTemplateModel.h"

QT_BEGIN_NAMESPACE
namespace Ui {
class SceneTemplateContainer;
}
QT_END_NAMESPACE

class SceneTemplateMainScene;
class SceneTemplateDetailScene;

// Port of PLSSceneTemplateContainer: top-level dialog containing main and detail pages.
class SceneTemplateContainer : public QDialog {
	Q_OBJECT
public:
	explicit SceneTemplateContainer(QWidget *parent = nullptr);
	~SceneTemplateContainer() override;

	void showMainSceneTemplatePage();
	void showDetailSceneTemplatePage(const SceneTemplateItem &model);
	void showInstallFailureAlert();

	QPixmap &getAIBadge();
	QPixmap &getAILongBadge();

protected:
	void closeEvent(QCloseEvent *event) override;
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;

signals:
	void visibilityChanged(bool visible);

private:
	Ui::SceneTemplateContainer *ui;

	QPixmap m_pixmapAIBadge;
	QPixmap m_pixmapAILongBadge;
};
