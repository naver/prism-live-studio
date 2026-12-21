/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "SceneTemplateDetailScene.h"
#include "ui_SceneTemplateDetailScene.h"

#include "SceneTemplateContainer.h"
#include "SceneTemplateMediaManage.h"
#include "SceneTemplateWidgets.h"
#include "SceneTemplateHelpers.h"
#include "SceneTemplateMainScene.h"
#include "MediaRender.h"
#include "PLSNodeManager.h"
#include "PLSSceneTemplateResourceMgr.h"

#include <QDialogButtonBox>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QIcon>
#include <QLabel>
#include <QPixmap>
#include <QPointer>
#include <QShowEvent>
#include <obs-module.h>

#include "liblog.h"
#include <EventBus.h>
#include <IOBSThemeAPI.h>
#include <libprism.h>

static const char *MODULE_NAME = "prism-scene-template";

static SceneTemplateContainer *findContainer(QWidget *w)
{
	while (w) {
		if (auto *c = qobject_cast<SceneTemplateContainer *>(w))
			return c;
		w = w->parentWidget();
	}
	return nullptr;
}

SceneTemplateDetailScene::SceneTemplateDetailScene(QWidget *parent) : QWidget(parent), ui(new Ui::SceneTemplateDetailScene)
{
	ui->setupUi(this);
	ui->mainSceneImageView->setProperty("scaleImageInBackground", true);
	ui->mainSceneVideoView->setLoadingOverlayEnabled(false);
	m_previewLoadingLabel = new QLabel(ui->displayFrame);
	m_previewLoadingLabel->setObjectName("detailPreviewLoadingLabel");
	m_previewLoadingLabel->setAlignment(Qt::AlignCenter);
	m_previewLoadingLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
	m_previewLoadingLabel->setAttribute(Qt::WA_StyledBackground);
	m_previewLoadingLabel->setStyleSheet(QStringLiteral("background-color: rgba(30, 30, 31, 204);"));
	m_previewLoadingLabel->hide();
	m_previewLoadingAnimation = std::make_unique<PLSLoadingAnimation>(loadingStyleForCurrentTheme(), [this](const QPixmap &pix) {
		m_previewLoadingLabel->setPixmap(pix.scaled(24, 24, Qt::KeepAspectRatio, Qt::SmoothTransformation));
	});
	ui->displayFrame->installEventFilter(this);
	connect(ui->mainSceneImageView, &SceneTemplateImageView::imageLoadCompleted, this, [this](const QString &path, bool success) {
		if (path != m_selectedPreviewPath)
			return;
		if (success)
			setPreviewLoading(false);
		else
			failSelectedPreview(QStringLiteral("image decode failed"));
	});
	connect(ui->mainSceneVideoView, &MediaRender::cachedVideoFrameReady, this, [this](const QString &path) {
		if (path == m_selectedPreviewPath)
			setPreviewLoading(false);
	});
	connect(ui->mainSceneVideoView, &MediaRender::videoPlaybackFirstFrame, this, [this](const QString &path) {
		if (path != m_selectedPreviewPath)
			return;
		setPreviewLoading(false);
		if (m_detailPlaybackStartedLogged)
			return;
		m_detailPlaybackStartedLogged = true;
		const qint64 firstFrameTimestampMs = QDateTime::currentMSecsSinceEpoch();
		const QString firstFrameTimestamp = QDateTime::fromMSecsSinceEpoch(firstFrameTimestampMs).toString(Qt::ISODateWithMs);
		const qint64 clickToFirstFrameMs = m_openClickTimestampMs > 0 ? firstFrameTimestampMs - m_openClickTimestampMs : -1;
		const qint64 visibleToFirstFrameMs = m_detailVisibleTimer.isValid() ? m_detailVisibleTimer.elapsed() : -1;
		PLS_INFO(MODULE_NAME,
			 "scene template detail video first frame displayed: item=%s, file=%s, timestamp=%s, click_to_first_frame_ms=%lld, displayed_to_first_frame_ms=%lld",
			 qUtf8Printable(m_item.itemId()), qUtf8Printable(QFileInfo(path).fileName()), qUtf8Printable(firstFrameTimestamp), static_cast<long long>(clickToFirstFrameMs),
			 static_cast<long long>(visibleToFirstFrameMs));
	});
	connect(ui->mainSceneVideoView, &MediaRender::videoPlaybackFailed, this, [this](const QString &path) {
		if (path == m_selectedPreviewPath)
			failSelectedPreview(QStringLiteral("video playback failed"));
	});
	connect(PLS_SCENE_TEMPLATE_RESOURCE, &CategorySceneTemplate::onItemResourcesDownloaded, this,
		[this](const SceneTemplateItem &item, pls::rsm::ResourceType resourceType, pls::rsm::State state) {
			pls_async_call_mt(this, [this, item, resourceType, state]() {
				if (item.itemId() != m_openItemId || item.itemId() != m_item.itemId())
					return;
				const bool hasDetailThumbnails = pls::rsm::contains(resourceType, pls::rsm::ResourceType::DetailThumbnails);
				const bool hasDetailPreviewResources = pls::rsm::contains(resourceType, pls::rsm::ResourceType::DetailPreviewResources);
				if (!hasDetailThumbnails && !hasDetailPreviewResources)
					return;
				m_item = item;
				if (hasDetailPreviewResources) {
					++m_detailPreviewCheckGeneration;
					m_previewResourceState = state == pls::rsm::State::Ok ? PreviewResourceState::Validated : PreviewResourceState::Unvalidated;
				}
				if (state != pls::rsm::State::Ok)
					showResourceFailureToast();
				if (hasDetailThumbnails && isVisible())
					populateDetailThumbnails(item, state);
				if (!hasDetailPreviewResources)
					return;
				const auto previewPath = m_item.detailPreviewPathForThumbnail(m_selectedThumbnailPath);
				if (previewPath.isEmpty() || !QFileInfo::exists(previewPath)) {
					failSelectedPreview(QStringLiteral("preview file missing after download"));
					return;
				}
				const bool previewChanged = m_selectedPreviewPath != previewPath;
				m_selectedPreviewPath = previewPath;
				if (previewChanged)
					setPreviewLoading(true);
				for (auto iter = m_contentViewCache.cbegin(); iter != m_contentViewCache.cend(); ++iter) {
					if (auto *imageView = qobject_cast<SceneTemplateImageView *>(iter.value())) {
						const auto path = m_item.detailPreviewPathForThumbnail(iter.key());
						imageView->setVideoBadgeVisible(!path.isEmpty() && PLS_SCENE_TEMPLATE_MEDIA_MANAGE->isVideoType(path));
					}
				}
				bool indexOk = false;
				const int sceneIndex = QFileInfo(m_selectedThumbnailPath).completeBaseName().section(QLatin1Char('_'), -1).toInt(&indexOk) - 1;
				updateMainSceneResourcePath(previewPath, indexOk ? sceneIndex : 0);
			});
	});

	ui->returnButton->setFixedHeight(30);
	ui->leftFrame->setFixedHeight(125);
	ui->rightFrame->setFixedSize(240, 125);
	ui->detailSceneTipButton->setFixedSize(18, 18);
	ui->detailSceneTipButton->setIconSize(QSize(18, 18));
	const auto updateHelpIcon = [this](bool isLightTheme) {
		const QString themeName = isLightTheme ? QStringLiteral("Light") : QStringLiteral("Dark");
		const auto loadHelpPixmap = [this, &themeName](const char *state) {
			const QByteArray path = QStringLiteral("resources/images/%1/scene-template/ic_scene_help_%2.svg")
						.arg(themeName, QString::fromLatin1(state))
						.toUtf8();
			return loadModulePixmap(path.constData());
		};
		QIcon helpIcon;
		helpIcon.addPixmap(loadHelpPixmap("normal"), QIcon::Normal, QIcon::Off);
		helpIcon.addPixmap(loadHelpPixmap("hover"), QIcon::Active, QIcon::Off);
		ui->detailSceneTipButton->setIcon(helpIcon);
	};
	const auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
	updateHelpIcon(theme && theme->isLight());
	connect(pls_event_bus(), &pls::EventBus::themeChanged, this, [this, updateHelpIcon] {
		const auto currentTheme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
		updateHelpIcon(currentTheme && currentTheme->isLight());
	});
	// Separator dot between detailSceneTipButton and detailSceneCountLabel, matching the
	// original (#detailSceneRoundLabel rendered at a fixed 4x4 via round.svg).
	ui->detailSceneRoundLabel->setPixmap(loadModulePixmap("resources/images/Dark/scene-template/round.svg"));
	ui->chooseListFrame->setFixedWidth(200);
	ui->installButton->setFixedSize(180, 40);

	connect(ui->returnButton, &SceneTemplateReturnButton::clicked, this, [this] {
		PLS_INFO(MODULE_NAME, "In Scene Template Detail Window, the return button has been clicked.");
		removeImageAndVideoView();
		emit returnRequested();
	});

	ui->detailSceneNameLabel->installEventFilter(this);
	ui->scrollArea->setContentsMargins(0, 0, 0, 0);
	ui->mainSceneVideoView->setVisible(false);
	ui->mainSceneImageView->setVisible(false);
	ui->detailSceneTipButton->setHidden(true);
	ui->detailSceneTipButton->setToolTip(obs_module_text("SceneTemplate.Detail.Scene.Resolution.Tip"));

	ui->verticalLayout_5->setContentsMargins(29, 24, 0, 29);

}

SceneTemplateDetailScene::~SceneTemplateDetailScene()
{
	delete ui;
}

void SceneTemplateDetailScene::clearPreview()
{
	++m_resourceValidationGeneration;
	++m_detailPreviewCheckGeneration;
	++m_toastRefreshGeneration;
	m_previewResourceState = PreviewResourceState::Unvalidated;
	if (m_toast)
		m_toast->setRefreshing(false);
	setPreviewLoading(false);
	removeImageAndVideoView();
	m_item = SceneTemplateItem();
	m_selectedThumbnailPath.clear();
	m_selectedPreviewPath.clear();
	m_openItemId.clear();
	m_openClickTimestampMs = 0;
	m_detailVisibleTimer.invalidate();
	m_detailPlaybackStartedLogged = false;
}

void SceneTemplateDetailScene::setOpenClickTimestamp(const QString &itemId, qint64 timestampMs)
{
	m_openItemId = itemId;
	m_openClickTimestampMs = timestampMs;
	m_detailVisibleTimer.invalidate();
	m_detailPlaybackStartedLogged = false;
}

void SceneTemplateDetailScene::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	m_detailVisibleTimer.start();
	const qint64 displayedAtMs = QDateTime::currentMSecsSinceEpoch();
	const QString displayedAt = QDateTime::fromMSecsSinceEpoch(displayedAtMs).toString(Qt::ISODateWithMs);
	const qint64 clickToDisplayMs = m_openClickTimestampMs > 0 ? displayedAtMs - m_openClickTimestampMs : -1;
	PLS_INFO(MODULE_NAME, "scene template detail page displayed: item=%s, timestamp=%s, click_to_display_ms=%lld", qUtf8Printable(m_openItemId), qUtf8Printable(displayedAt),
		 static_cast<long long>(clickToDisplayMs));
}

bool SceneTemplateDetailScene::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == ui->displayFrame && event->type() == QEvent::Resize) {
		m_previewLoadingLabel->setGeometry(ui->displayFrame->rect());
	}
	if (watched == ui->detailSceneNameLabel && event->type() == QEvent::Resize) {
		QString text = ui->detailSceneNameLabel->fontMetrics().elidedText(m_item.title(), Qt::ElideRight, ui->detailSceneNameLabel->maximumWidth());
		ui->detailSceneNameLabel->setText(text);
	}
	return QWidget::eventFilter(watched, event);
}

void SceneTemplateDetailScene::removeImageAndVideoView()
{
	QLayoutItem *child = nullptr;
	while ((child = ui->verticalResourceLayout->takeAt(0))) {
		delete child; // takeAt() transfers ownership of the QLayoutItem (not the widget) to us.
	}

	for (auto *view : m_contentViewCache) {
		view->setHasBorder(false);
		view->setVisible(false);
		view->setProperty("keepAspectRatioByExpanding", false);
		if (auto *videoView = qobject_cast<MediaRender *>(view)) {
			PLS_SCENE_TEMPLATE_MEDIA_MANAGE->stopPlayVideo(videoView);
			videoView->clearVideoFrame();
		}
		view->deleteLater();
	}

	m_contentViewCache.clear();
	PLS_SCENE_TEMPLATE_MEDIA_MANAGE->clearViewCache();
	m_preClickView = nullptr;
	ui->mainSceneImageView->updateImagePath(QString());
	PLS_SCENE_TEMPLATE_MEDIA_MANAGE->stopPlayVideo(ui->mainSceneVideoView);
	// Clear the stale decoded frame immediately on return-to-list, so reopening the detail page
	// (this template or another one) never briefly shows whatever video was playing here before.
	ui->mainSceneVideoView->clearVideoFrame();
}

void SceneTemplateDetailScene::updateMainSceneResourcePath(const QString &path, int iIndex)
{
	PLS_INFO(MODULE_NAME, "scene template preview display: item=%s, index=%d, file=%s, exists=%d", qUtf8Printable(m_item.itemId()), iIndex, qUtf8Printable(QFileInfo(path).fileName()),
		 !path.isEmpty() && QFileInfo::exists(path));
	if (PLS_SCENE_TEMPLATE_MEDIA_MANAGE->isVideoType(path)) {
		// No upfront stopPlayVideo() here: startPlayVideo() below now reuses mainSceneVideoView's
		// media worker and queues the source switch away from the UI thread.
		ui->mainSceneVideoView->setVisible(true);
		ui->mainSceneImageView->setVisible(false);
		PLS_SCENE_TEMPLATE_MEDIA_MANAGE->startPlayVideo(path, ui->mainSceneVideoView);
	} else if (PLS_SCENE_TEMPLATE_MEDIA_MANAGE->isImageType(path)) {
		PLS_SCENE_TEMPLATE_MEDIA_MANAGE->stopPlayVideo(ui->mainSceneVideoView);
		ui->mainSceneVideoView->setVisible(false);
		ui->mainSceneImageView->updateImagePath(path);
		ui->mainSceneImageView->setVisible(true);
	} else {
		PLS_SCENE_TEMPLATE_MEDIA_MANAGE->stopPlayVideo(ui->mainSceneVideoView);
		ui->mainSceneVideoView->setVisible(false);
		if (path.isEmpty()) {
			ui->mainSceneImageView->hide();
			return;
		}
		ui->mainSceneImageView->updateImagePath(path);
		ui->mainSceneImageView->setVisible(true);
	}
}

void SceneTemplateDetailScene::updateUI(const SceneTemplateItem &model)
{
	++m_resourceValidationGeneration;
	++m_detailPreviewCheckGeneration;
	++m_toastRefreshGeneration;
	m_previewResourceState = PreviewResourceState::Unvalidated;
	m_resourceToastShown = false;
	if (m_toast) {
		m_toast->setRefreshing(false);
		m_toast->hide();
	}
	setPreviewLoading(false);
	m_selectedPreviewPath.clear();
	removeImageAndVideoView();

	m_item = model;

	ui->detailSceneNameLabel->setText(model.title());

	QString resolution = QString("%1 x %2").arg(model.width()).arg(model.height());
	ui->detailResolutionLabel->setText(QString(obs_module_text("SceneTemplate.Detail.Scene.Resolution")).arg(resolution));

	bool isVertical = model.width() > 0 && model.height() > 0 && model.width() < model.height();
	ui->detailSceneTipButton->setVisible(isVertical);
	if (ui->detailSceneTipButton->isHidden())
		ui->horizontalSpacer_4->changeSize(0, 0);
	else
		ui->horizontalSpacer_4->changeSize(4, 0, QSizePolicy::Fixed, QSizePolicy::Minimum);

	QString sceneCount = QString(obs_module_text("SceneTemplate.Scene.Count")).arg(model.scenesNumber());
	ui->detailSceneCountLabel->setText(sceneCount);

	populateDetailThumbnails(model);
	const auto itemId = model.itemId();
	const auto validationGeneration = m_resourceValidationGeneration;
	const QPointer<SceneTemplateDetailScene> self(this);
	// checkItem runs the required-file validation on libresource's worker instead of blocking this page.
	pls::rsm::getResourceManager()->checkItem(PLS_RSM_CID_SCENE_TEMPLATES_V2, itemId, QPointer<QObject>(this),
								  [self, itemId, validationGeneration](pls::rsm::Item, bool ok) {
		if (!self || self->m_resourceValidationGeneration != validationGeneration || self->m_item.itemId() != itemId || ok)
			return;

		PLS_SCENE_TEMPLATE_RESOURCE->downloadItem(itemId, pls::rsm::ResourceType::DetailThumbnails, self, [self, itemId, validationGeneration](pls::rsm::Item, pls::rsm::State state) {
			if (!self || self->m_resourceValidationGeneration != validationGeneration || self->m_item.itemId() != itemId)
				return;
			if (state != pls::rsm::State::Ok)
				self->showResourceFailureToast();
		});
								  }, pls::rsm::ResourceType::DetailThumbnails);

	if (auto *pDialog = findContainer(this)) {
		if (model.isAI()) {
			ui->mainSceneImageView->showAIBadge(pDialog->getAILongBadge(), true);
			ui->mainSceneVideoView->showAIBadge(pDialog->getAILongBadge(), true);
		} else {
			ui->mainSceneImageView->showAIBadge(QPixmap(), true);
			ui->mainSceneVideoView->showAIBadge(QPixmap(), true);
		}
	}
}

void SceneTemplateDetailScene::populateDetailThumbnails(const SceneTemplateItem &model, pls::rsm::State downloadState)
{
	const QString previousSelection = m_selectedThumbnailPath;
	QMap<QString, SceneTemplateContentView *> reusableViews = m_contentViewCache;
	while (auto *layoutItem = ui->verticalResourceLayout->takeAt(0)) {
		if (auto *widget = layoutItem->widget())
			widget->hide();
		delete layoutItem;
	}
	m_contentViewCache.clear();
	m_preClickView = nullptr;

	const QString thumbnailDir = QDir(model.resourcePath()).filePath(QString::fromLatin1(scene_template::kDetailThumbnailDirectory));
	const auto downloadedPaths = model.resource.detailSceneThumbnailPathList();
	const int metadataThumbnailCount = qMax(1, model.scenesNumber());
	int thumbnailCount = metadataThumbnailCount;
	if (downloadState == pls::rsm::State::Ok) {
		thumbnailCount = qMax(1, downloadedPaths.size());
	} else if (downloadState == pls::rsm::State::Initialized && !downloadedPaths.isEmpty()) {
		thumbnailCount = downloadedPaths.size();
	}
	for (int i = 0; i < thumbnailCount; ++i) {
		const int sceneIndex = i + 1;
		const QString path = QDir(thumbnailDir).filePath(QString::fromLatin1(scene_template::kDetailSceneThumbnailPrefix) + QString::number(sceneIndex) +
								      QStringLiteral(".png"));
		const bool exists = downloadedPaths.contains(path) && QFileInfo::exists(path);
		auto *imageView = qobject_cast<SceneTemplateImageView *>(reusableViews.take(path));
		if (!imageView) {
			imageView = new SceneTemplateImageView(ui->scrollAreaWidgetContents);
			imageView->setFixedSize(150, 84);
			connect(imageView, &SceneTemplateImageView::clicked, this, [this, path, i](SceneTemplateImageView *) {
				setSelectedViewBorder(path, i);
			});
		}
		const QString imagePath = exists ? path : QString();
		if (imageView->imagePath() != imagePath)
			imageView->updateImagePath(imagePath);
		const auto previewPath = model.detailPreviewPathForThumbnail(path);
		PLS_INFO(MODULE_NAME, "scene template detail thumbnail display: item=%s, index=%d, file=%s, image_file=%s, exists=%d, preview_file=%s, preview_exists=%d",
			 qUtf8Printable(model.itemId()), sceneIndex, qUtf8Printable(QFileInfo(path).fileName()), qUtf8Printable(QFileInfo(imageView->imagePath()).fileName()), exists,
			 qUtf8Printable(QFileInfo(previewPath).fileName()), !previewPath.isEmpty() && QFileInfo::exists(previewPath));
		imageView->setVideoBadgeVisible(!previewPath.isEmpty() && PLS_SCENE_TEMPLATE_MEDIA_MANAGE->isVideoType(previewPath));
		imageView->setCursor(Qt::PointingHandCursor);
		ui->verticalResourceLayout->addWidget(imageView);
		imageView->setProperty("keepAspectRatioByExpanding", true);
		imageView->show();
		m_contentViewCache.insert(path, imageView);
	}
	for (auto *staleView : reusableViews)
		if (staleView)
			staleView->deleteLater();
	ui->verticalResourceLayout->addStretch();
	const QString firstThumbnailPath = QDir(thumbnailDir).filePath(QString::fromLatin1(scene_template::kDetailSceneThumbnailPrefix) + QStringLiteral("1.png"));
	m_selectedThumbnailPath = m_contentViewCache.contains(previousSelection) ? previousSelection : firstThumbnailPath;
	if (previousSelection == m_selectedThumbnailPath) {
		m_preClickView = m_contentViewCache.value(m_selectedThumbnailPath);
		for (auto *view : m_contentViewCache)
			view->setHasBorder(view == m_preClickView);
	} else {
		bool ok = false;
		const int selectedIndex = QFileInfo(m_selectedThumbnailPath).completeBaseName().section(QLatin1Char('_'), -1).toInt(&ok) - 1;
		setSelectedViewBorder(m_selectedThumbnailPath, ok ? selectedIndex : 0);
	}
	ui->scrollArea->ensureVisible(0, 0);
}

void SceneTemplateDetailScene::setSelectedViewBorder(const QString &path, int iIndex)
{
	m_detailPlaybackStartedLogged = false;
	auto *view = m_contentViewCache.value(path);
	if (view && view != m_preClickView) {
		if (m_preClickView)
			m_preClickView->setHasBorder(false);
		m_preClickView = view;
		m_preClickView->setHasBorder(true);
	}
	m_selectedThumbnailPath = path;
	if (m_previewResourceState != PreviewResourceState::Validated) {
		m_selectedPreviewPath.clear();
		setPreviewLoading(true);
		updateMainSceneResourcePath(QString(), iIndex);
		checkPreviewResources();
		return;
	}
	showSelectedPreview(iIndex);
	PLS_INFO(MODULE_NAME, "Scene Template detail resource changed: file=%s", qUtf8Printable(QFileInfo(path).fileName()));
}

void SceneTemplateDetailScene::checkPreviewResources()
{
	const auto itemId = m_item.itemId();
	if (itemId.isEmpty() || m_previewResourceState == PreviewResourceState::Checking || m_previewResourceState == PreviewResourceState::Downloading)
		return;

	m_previewResourceState = PreviewResourceState::Checking;
	const auto validationGeneration = m_resourceValidationGeneration;
	const auto checkGeneration = ++m_detailPreviewCheckGeneration;
	const QPointer<SceneTemplateDetailScene> self(this);
	// Validate once per detail-page visit; thumbnail changes reuse this result.
	pls::rsm::getResourceManager()->checkItem(PLS_RSM_CID_SCENE_TEMPLATES_V2, itemId, QPointer<QObject>(this),
								  [self, itemId, validationGeneration, checkGeneration](pls::rsm::Item item, bool ok) {
		if (!self || self->m_resourceValidationGeneration != validationGeneration || self->m_detailPreviewCheckGeneration != checkGeneration || self->m_item.itemId() != itemId)
			return;

		if (ok) {
			self->m_previewResourceState = PreviewResourceState::Validated;
			self->m_item = PLS_SCENE_TEMPLATE_RESOURCE->makeItem(item, true);
			const int sceneIndex = qMax(0, QFileInfo(self->m_selectedThumbnailPath).completeBaseName().section(QLatin1Char('_'), -1).toInt() - 1);
			self->showSelectedPreview(sceneIndex);
			return;
		}

		self->m_previewResourceState = PreviewResourceState::Downloading;
		PLS_SCENE_TEMPLATE_RESOURCE->downloadItem(
			itemId, pls::rsm::ResourceType::DetailPreviewResources, self,
			[self, itemId, validationGeneration, checkGeneration](pls::rsm::Item downloadedItem, pls::rsm::State state) {
				if (!self || self->m_resourceValidationGeneration != validationGeneration || self->m_detailPreviewCheckGeneration != checkGeneration ||
				    self->m_item.itemId() != itemId)
					return;

				if (state != pls::rsm::State::Ok) {
					self->m_previewResourceState = PreviewResourceState::Unvalidated;
					self->failSelectedPreview(QStringLiteral("preview resource download failed"));
					return;
				}

				self->m_previewResourceState = PreviewResourceState::Validated;
				self->m_item = PLS_SCENE_TEMPLATE_RESOURCE->makeItem(downloadedItem, true);
				const int sceneIndex = qMax(0, QFileInfo(self->m_selectedThumbnailPath).completeBaseName().section(QLatin1Char('_'), -1).toInt() - 1);
				self->showSelectedPreview(sceneIndex);
			});
								  }, pls::rsm::ResourceType::DetailPreviewResources);
}

void SceneTemplateDetailScene::showSelectedPreview(int iIndex)
{
	const auto previewPath = m_item.detailPreviewPathForThumbnail(m_selectedThumbnailPath);
	if (previewPath.isEmpty()) {
		failSelectedPreview(QStringLiteral("preview file missing from cached package"));
		return;
	}
	if (!QFileInfo::exists(previewPath)) {
		m_previewResourceState = PreviewResourceState::Unvalidated;
		m_selectedPreviewPath.clear();
		setPreviewLoading(true);
		updateMainSceneResourcePath(QString(), iIndex);
		checkPreviewResources();
		return;
	}

	const bool previewChanged = m_selectedPreviewPath != previewPath;
	m_selectedPreviewPath = previewPath;
	if (previewChanged)
		setPreviewLoading(true);
	updateMainSceneResourcePath(previewPath, iIndex);
}

void SceneTemplateDetailScene::setPreviewLoading(bool loading)
{
	if (!m_previewLoadingLabel)
		return;
	if (!loading) {
		m_previewLoadingAnimation->stop();
		m_previewLoadingLabel->hide();
		return;
	}
	m_previewLoadingLabel->setGeometry(ui->displayFrame->rect());
	m_previewLoadingLabel->show();
	m_previewLoadingLabel->raise();
	m_previewLoadingAnimation->start();
}

void SceneTemplateDetailScene::failSelectedPreview(const QString &reason)
{
	if (m_previewResourceState == PreviewResourceState::Validated && !m_selectedPreviewPath.isEmpty() && !QFileInfo::exists(m_selectedPreviewPath)) {
		m_previewResourceState = PreviewResourceState::Unvalidated;
		m_selectedPreviewPath.clear();
		setPreviewLoading(true);
		updateMainSceneResourcePath(QString(), 0);
		checkPreviewResources();
		return;
	}
	PLS_WARN(MODULE_NAME, "scene template detail preview unavailable: item=%s, reason=%s", qUtf8Printable(m_item.itemId()), qUtf8Printable(reason));
	setPreviewLoading(false);
	PLS_SCENE_TEMPLATE_MEDIA_MANAGE->stopPlayVideo(ui->mainSceneVideoView);
	ui->mainSceneVideoView->clearVideoFrame();
	ui->mainSceneVideoView->hide();
	ui->mainSceneImageView->updateImagePath(QString());
	ui->mainSceneImageView->show();
	m_selectedPreviewPath.clear();
	showResourceFailureToast();
}

void SceneTemplateDetailScene::showResourceFailureToast()
{
	if (m_resourceToastShown)
		return;
	m_resourceToastShown = true;
	if (!m_toast) {
		m_toast = new SceneTemplateToast(this);
		m_toast->setObjectName("toastView");
		connect(m_toast, &SceneTemplateToast::refreshRequested, this, [this]() {
			const auto retryItemId = m_item.itemId();
			if (retryItemId.isEmpty())
				return;

			const auto refreshGeneration = ++m_toastRefreshGeneration;
			m_toast->setRefreshing(true);
			const auto resourceTypes = pls::rsm::ResourceType::DetailThumbnails | pls::rsm::ResourceType::DetailPreviewResources;
			PLS_SCENE_TEMPLATE_RESOURCE->downloadItem(retryItemId, resourceTypes, this, [this, retryItemId, refreshGeneration](pls::rsm::Item, pls::rsm::State state) {
				pls_async_call_mt(this, [this, retryItemId, refreshGeneration, state]() {
					if (!m_toast || m_item.itemId() != retryItemId || m_toastRefreshGeneration != refreshGeneration)
						return;
					m_toast->setRefreshing(false);
					if (state == pls::rsm::State::Ok) {
						m_toast->close();
					}
				});
			});
		});
	}
	m_toast->customResize();
	m_toast->move(width() - m_toast->width() - 20, 20);
	m_toast->show();
	m_toast->raise();
}

void SceneTemplateDetailScene::on_installButton_clicked()
{
	if (!ui->installButton->startInstall())
		return;
	const SceneTemplateItem item = m_item;
	emit PLS_SCENE_TEMPLATE_MEDIA_MANAGE->installRequested(item, ui->installButton);
}
