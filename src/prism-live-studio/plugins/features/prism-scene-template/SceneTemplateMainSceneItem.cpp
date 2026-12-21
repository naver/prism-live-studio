/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "SceneTemplateMainSceneItem.h"
#include "ui_SceneTemplateMainSceneItem.h"
#include "SceneTemplateContainer.h"
#include "SceneTemplateHelpers.h"

#include <QCursor>
#include <QDialogButtonBox>
#include <obs-module.h>

#include "liblog.h"
#include <EventBus.h>
#include <libprism.h>

static const char *MODULE_NAME = "prism-scene-template";
static constexpr int NAME_MAX_WIDTH = 196;

static SceneTemplateContainer *findContainer(QWidget *w)
{
	while (w) {
		if (auto *c = qobject_cast<SceneTemplateContainer *>(w))
			return c;
		w = w->parentWidget();
	}
	return nullptr;
}

SceneTemplateMainSceneItem::SceneTemplateMainSceneItem(QWidget *parent) : QWidget(parent), ui(new Ui::SceneTemplateMainSceneItem)
{
	ui->setupUi(this);
	setAttribute(Qt::WA_StyledBackground);
	setFixedSize(260, 284);
	ui->mainSceneTopImageView->setFixedSize(240, 135);
	ui->mainSceneInstallView->setVisible(false);

	ui->mainSceneTopImageView->setProperty("keepAspectRatioByExpanding", true);
	ui->mainSceneLeftImageView->setProperty("keepAspectRatioByExpanding", true);
	ui->mainSceneRightImageView->setProperty("keepAspectRatioByExpanding", true);

	ui->nameLabel->setMaximumWidth(NAME_MAX_WIDTH);
	ui->roundLabel->setFixedSize(4, 4);
	// Matches SceneTemplateDetailScene's detailSceneRoundLabel, which already loads this icon;
	// the main list card's round separator dot was missing it.
	ui->roundLabel->setPixmap(loadModulePixmap("resources/images/Dark/scene-template/round.svg"));
	ui->nameLabel->installEventFilter(this);

	ui->detailButton->setText(obs_module_text("SceneTemplate.View.Detail.Button"));
	ui->detailButton->setFixedSize(80, 40);
	ui->installButton->setFixedSize(150, 40);
	ui->mainSceneIntroView->setAttribute(Qt::WA_StyledBackground);
	ui->mainSceneInstallView->setAttribute(Qt::WA_StyledBackground);

	connect(ui->mainSceneTopImageView, &SceneTemplateImageView::clicked, this, [this] { emitDetailRequestedIfReady(); });
	connect(ui->mainSceneLeftImageView, &SceneTemplateImageView::clicked, this, [this] { emitDetailRequestedIfReady(); });
	connect(ui->mainSceneRightImageView, &SceneTemplateImageView::clicked, this, [this] { emitDetailRequestedIfReady(); });

	connect(ui->detailButton, &QPushButton::clicked, this, [this] { emitDetailRequestedIfReady(); });
	connect(ui->installButton, &SceneInstallButton::clicked, this, [this] {
		if (!ui->installButton->startInstall())
			return;
		const SceneTemplateItem item = m_item;
		emit installRequested(item, ui->installButton);
	});

	QObject::connect(&m_checkMouseLeaveTimer, &QTimer::timeout, this, [this] { checkMouseLeaveEvent(); });
}

SceneTemplateMainSceneItem::~SceneTemplateMainSceneItem()
{
	m_checkMouseLeaveTimer.stop();
	delete ui;
}

void SceneTemplateMainSceneItem::updateUI(const SceneTemplateItem &model)
{
	const bool wasHovering = m_hoverEnter;
	resetVisualState();

	m_item = model;

	// ItemIntroView logic
	QString nameText = ui->nameLabel->fontMetrics().elidedText(m_item.title(), Qt::ElideRight, NAME_MAX_WIDTH);
	ui->nameLabel->setText(nameText);
	ui->resolutionLabel->setText(QString("%1 x %2").arg(model.width()).arg(model.height()));
	ui->sceneCountLabel->setText(QString(obs_module_text("SceneTemplate.Scene.Count")).arg(model.scenesNumber()));

	ui->mainSceneTopImageView->updateImagePath(m_item.resource.mainSceneImagePath());
	ui->mainSceneLeftImageView->updateImagePath(m_item.resource.mainSceneThumbnail_1());
	ui->mainSceneRightImageView->updateImagePath(m_item.resource.mainSceneThumbnail_2());

	// InstallView enabled state
	const bool hasItem = !m_item.itemId().isEmpty();
	ui->detailButton->setEnabled(hasItem);
	ui->installButton->setEnableState(hasItem);

	if (SceneTemplateContainer *pDialog = findContainer(this)) {
		if (model.isAI()) {
			ui->mainSceneTopImageView->showAIBadge(pDialog->getAIBadge(), false);
		} else {
			ui->mainSceneTopImageView->showAIBadge(QPixmap(), false);
		}
	}

	// Preserve the install/detail hover controls when an item refreshes beneath the cursor.
	if (wasHovering) {
		m_hoverEnter = true;
		m_checkMouseLeaveTimer.start(100);
		showHoverUI();
	}
}

// Resets hover view state only, not m_item: a widget can sit evicted-but-cached here
// (see SceneTemplateMainScene::updateSceneList()) between calls, and getItem() on such a
// widget is expected to still report the last item it rendered until the next updateUI().
void SceneTemplateMainSceneItem::resetVisualState()
{
	m_checkMouseLeaveTimer.stop();
	m_hoverEnter = false;

	ui->mainSceneIntroView->setVisible(true);
	ui->mainSceneInstallView->setVisible(false);
	ui->mainSceneTopImageView->setVisible(true);
}

// Wait until the main thumbnail package is ready before opening the detail page.
void SceneTemplateMainSceneItem::emitDetailRequestedIfReady()
{
	if (!m_item.itemId().isEmpty())
		emit detailRequested(m_item);
}

void SceneTemplateMainSceneItem::enterEvent(QEnterEvent *event)
{
	checkMouseEnterEvent();
	QWidget::enterEvent(event);
}

void SceneTemplateMainSceneItem::leaveEvent(QEvent *event)
{
	checkMouseLeaveEvent();
	QWidget::leaveEvent(event);
}

void SceneTemplateMainSceneItem::checkMouseEnterEvent()
{
	if (rect().contains(mapFromGlobal(QCursor::pos())) && !m_hoverEnter) {
		m_hoverEnter = true;
		m_checkMouseLeaveTimer.stop();
		m_checkMouseLeaveTimer.start(100);
		showHoverUI();
	}
}

void SceneTemplateMainSceneItem::checkMouseLeaveEvent()
{
	if (!rect().contains(mapFromGlobal(QCursor::pos())) && m_hoverEnter) {
		m_hoverEnter = false;
		m_checkMouseLeaveTimer.stop();
		performMouseLeaveEvent();
	}
}

void SceneTemplateMainSceneItem::showHoverUI()
{
	ui->mainSceneInstallView->setVisible(true);
	ui->mainSceneIntroView->setVisible(false);
	ui->mainSceneTopImageView->setVisible(true);
}

void SceneTemplateMainSceneItem::performMouseLeaveEvent()
{
	ui->mainSceneIntroView->setVisible(true);
	ui->mainSceneInstallView->setVisible(false);
	ui->mainSceneTopImageView->setVisible(true);
}

bool SceneTemplateMainSceneItem::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == ui->nameLabel && event->type() == QEvent::Resize) {
		if (!m_item.title().isEmpty()) {
			QString nameText = ui->nameLabel->fontMetrics().elidedText(m_item.title(), Qt::ElideRight, NAME_MAX_WIDTH);
			ui->nameLabel->setText(nameText);
		}
	}
	return QWidget::eventFilter(watched, event);
}
