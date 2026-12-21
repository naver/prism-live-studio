/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "SceneTemplateContainer.h"
#include "ui_SceneTemplateContainer.h"

#include "SceneTemplateMainScene.h"
#include "SceneTemplateDetailScene.h"
#include "SceneTemplateMediaManage.h"
#include "MediaRender.h"
#include "SceneTemplateHelpers.h"

#include <obs-module.h>

#include <QCloseEvent>
#include <QShowEvent>
#include <QHideEvent>
#include <QDateTime>
#include <QPainter>
#include <QSvgRenderer>

#include "liblog.h"
#include "libprism.h"

static const char *MODULE_NAME = "prism-scene-template";

static QPixmap loadModulePixmapScaled(const char *relPath, const QSize &scaledSize = QSize())
{
	char *raw = obs_module_file(relPath);
	QString path = QString::fromUtf8(raw);
	bfree(raw);

	// SVG: render directly at target physical size using QSvgRenderer so that
	// vector content is rasterized at full resolution instead of being upscaled
	// from the SVG's small intrinsic size (which would produce blurry output).
	if (!scaledSize.isEmpty() && path.endsWith(".svg", Qt::CaseInsensitive)) {
		QSvgRenderer renderer(path);
		if (renderer.isValid()) {
			QPixmap pix(scaledSize);
			pix.fill(Qt::transparent);
			QPainter painter(&pix);
			renderer.render(&painter);
			return pix;
		}
	}

	QPixmap pix(path);
	if (!scaledSize.isEmpty() && !pix.isNull())
		pix = pix.scaled(scaledSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
	return pix;
}

SceneTemplateContainer::SceneTemplateContainer(QWidget *parent) : QDialog(parent, Qt::Window | Qt::WindowCloseButtonHint), ui(new Ui::SceneTemplateContainer)
{
	ui->setupUi(this);
	setAttribute(Qt::WA_DeleteOnClose);
	pls_use_css(this, {QStringLiteral("SceneTemplateToast"), QStringLiteral("SceneTemplateContainer")});

	resize(1145, 762);
	setWindowTitle(obs_module_text("SceneTemplate.Title"));

	connect(ui->mainPage, &SceneTemplateMainScene::detailRequested, this, &SceneTemplateContainer::showDetailSceneTemplatePage);
	connect(ui->detailPage, &SceneTemplateDetailScene::returnRequested, this, [this]() {
		showMainSceneTemplatePage();
		ui->mainPage->refreshFirstPageResources();
	});
	// TODO: pls_uistep_v2_ not available in this repo
}

SceneTemplateContainer::~SceneTemplateContainer()
{
	delete ui;
}

void SceneTemplateContainer::showMainSceneTemplatePage()
{
	PLS_INFO(MODULE_NAME, "Showing main scene template page.");
	ui->detailPage->clearPreview();
	ui->stackedWidget->setCurrentWidget(ui->mainPage);
}

void SceneTemplateContainer::showDetailSceneTemplatePage(const SceneTemplateItem &model)
{
	const qint64 clickTimestampMs = QDateTime::currentMSecsSinceEpoch();
	const QString clickTimestamp = QDateTime::fromMSecsSinceEpoch(clickTimestampMs).toString(Qt::ISODateWithMs);
	PLS_INFO(MODULE_NAME, "scene template detail open clicked: item=%s, timestamp=%s, timestamp_ms=%lld", qUtf8Printable(model.itemId()), qUtf8Printable(clickTimestamp),
		 static_cast<long long>(clickTimestampMs));
	ui->detailPage->setOpenClickTimestamp(model.itemId(), clickTimestampMs);
	ui->detailPage->updateUI(model);
	ui->stackedWidget->setCurrentWidget(ui->detailPage);
}

void SceneTemplateContainer::showInstallFailureAlert()
{
	sceneTemplateAlertView(this, obs_module_text("Alert.title"), obs_module_text("SceneTemplate.Install.Common.Error"), {{QDialogButtonBox::Ok, QObject::tr("OK")}},
			       QDialogButtonBox::Ok);
}

void SceneTemplateContainer::closeEvent(QCloseEvent *event)
{
	ui->detailPage->clearPreview();
	event->accept();
}

void SceneTemplateContainer::showEvent(QShowEvent *event)
{
	QDialog::showEvent(event);
	showMainSceneTemplatePage();
	ui->mainPage->beginListSession();
	ui->mainPage->showMainSceneView();
	emit visibilityChanged(true);
}

void SceneTemplateContainer::hideEvent(QHideEvent *event)
{
	QDialog::hideEvent(event);
	ui->mainPage->endListSession();

	// Stop all playing media players when hidden.
	for (auto *view : findChildren<MediaRender *>()) {
		PLS_SCENE_TEMPLATE_MEDIA_MANAGE->stopPlayVideo(view);
	}
	emit visibilityChanged(false);
}

QPixmap &SceneTemplateContainer::getAIBadge()
{
	if (m_pixmapAIBadge.isNull())
		m_pixmapAIBadge = loadModulePixmapScaled("resources/images/Dark/scene-template/ic_scene_badge_ai.svg", QSize(27 * 4, 27 * 4));
	return m_pixmapAIBadge;
}

QPixmap &SceneTemplateContainer::getAILongBadge()
{
	if (m_pixmapAILongBadge.isNull()) {
		const char *lang = obs_get_locale();
		QString langStr = QString(lang).split('-').first().toLower();

		if (langStr == "ko")
			m_pixmapAILongBadge = loadModulePixmapScaled("resources/images/Dark/scene-template/ic_scene_badge_ai_ko.svg", QSize(104 * 4, 32 * 4));
		else if (langStr == "id")
			m_pixmapAILongBadge = loadModulePixmapScaled("resources/images/Dark/scene-template/ic_scene_badge_ai_id.svg", QSize(175 * 4, 32 * 4));
		else if (langStr == "vi")
			m_pixmapAILongBadge = loadModulePixmapScaled("resources/images/Dark/scene-template/ic_scene_badge_ai_vi.svg", QSize(130 * 4, 32 * 4));
		else if (langStr == "pt")
			m_pixmapAILongBadge = loadModulePixmapScaled("resources/images/Dark/scene-template/ic_scene_badge_ai_pt.svg", QSize(152 * 4, 32 * 4));
		else if (langStr == "es")
			m_pixmapAILongBadge = loadModulePixmapScaled("resources/images/Dark/scene-template/ic_scene_badge_ai_es.svg", QSize(165 * 4, 32 * 4));
		else if (langStr == "ja")
			m_pixmapAILongBadge = loadModulePixmapScaled("resources/images/Dark/scene-template/ic_scene_badge_ai_ja.svg", QSize(99 * 4, 32 * 4));
		else
			m_pixmapAILongBadge = loadModulePixmapScaled("resources/images/Dark/scene-template/ic_scene_badge_ai_en.svg", QSize(143 * 4, 32 * 4));
	}
	return m_pixmapAILongBadge;
}
