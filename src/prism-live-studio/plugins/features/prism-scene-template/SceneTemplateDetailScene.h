/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QWidget>
#include <QMap>
#include <QElapsedTimer>
#include <QStringList>
#include <memory>
#include "SceneTemplateModel.h"
#include "SceneTemplateHelpers.h"

QT_BEGIN_NAMESPACE
namespace Ui {
class SceneTemplateDetailScene;
}
QT_END_NAMESPACE

class MediaRender;
class SceneTemplateToast;
class QLabel;
class PLSLoadingAnimation;
class QShowEvent;

// Port of PLSSceneTemplateDetailScene: shows detail view for one scene template.
class SceneTemplateDetailScene : public QWidget {
	Q_OBJECT

public:
	explicit SceneTemplateDetailScene(QWidget *parent = nullptr);
	~SceneTemplateDetailScene() override;

	void updateUI(const SceneTemplateItem &model);
	void clearPreview();
	void setOpenClickTimestamp(const QString &itemId, qint64 timestampMs);

signals:
	void returnRequested();

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;
	void showEvent(QShowEvent *event) override;

private slots:
	void on_installButton_clicked();

private:
	void removeImageAndVideoView();
	void updateMainSceneResourcePath(const QString &path, int iIndex);
	void setSelectedViewBorder(const QString &path, int iIndex);
	void checkPreviewResources();
	void showSelectedPreview(int iIndex);
	void populateDetailThumbnails(const SceneTemplateItem &model, pls::rsm::State downloadState = pls::rsm::State::Initialized);
	void showResourceFailureToast();
	void setPreviewLoading(bool loading);
	void failSelectedPreview(const QString &reason);

private:
	enum class PreviewResourceState { Unvalidated, Checking, Downloading, Validated };

	Ui::SceneTemplateDetailScene *ui;
	SceneTemplateItem m_item;

	QMap<QString, SceneTemplateContentView *> m_contentViewCache;
	SceneTemplateContentView *m_preClickView = nullptr;
	SceneTemplateToast *m_toast = nullptr;
	QLabel *m_previewLoadingLabel = nullptr;
	std::unique_ptr<PLSLoadingAnimation> m_previewLoadingAnimation;
	QString m_selectedThumbnailPath;
	QString m_selectedPreviewPath;
	QString m_openItemId;
	QElapsedTimer m_detailVisibleTimer;
	qint64 m_openClickTimestampMs = 0;
	bool m_resourceToastShown = false;
	bool m_detailPlaybackStartedLogged = false;
	quint64 m_resourceValidationGeneration = 0;
	quint64 m_detailPreviewCheckGeneration = 0;
	quint64 m_toastRefreshGeneration = 0;
	PreviewResourceState m_previewResourceState = PreviewResourceState::Unvalidated;
};
