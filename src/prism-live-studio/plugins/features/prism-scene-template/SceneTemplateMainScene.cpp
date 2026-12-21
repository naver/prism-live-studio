/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "SceneTemplateMainScene.h"
#include "ui_SceneTemplateMainScene.h"
#include "ui_SceneTemplateToast.h"

#include "SceneTemplateMainSceneItem.h"
#include "SceneTemplateMediaManage.h"
#include "PLSSceneTemplateResourceMgr.h"

#include <PLSTextLoadingView.h>

#include "EventBus.h"
#include "InstanceManager.h"
#include "IOBSThemeAPI.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QListView>
#include <QResizeEvent>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QScrollBar>
#include <QSizePolicy>
#include <QSize>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <algorithm>
#include <functional>
#include <obs-module.h>

#include "liblog.h"
#include "libutils-api.h"
#include <libprism.h>
#include <network-state.h>

static const char *MODULE_NAME = "prism-scene-template";

static constexpr int FLOW_H_SPACING = 15;
static constexpr int FLOW_V_SPACING = 15;
static constexpr int FLOW_MARGIN_LEFT = 30;
static constexpr int FLOW_MARGIN_RIGHT = 0;
static constexpr int FLOW_MARGIN_TOP = 0;
static constexpr int FLOW_MARGIN_BOTTOM = 10;
static constexpr int COMBO_BOX_WIDTH = 140;
static constexpr int COMBO_BOX_HEIGHT = 30;
static constexpr int kLoadMoreScrollThreshold = 15;
static constexpr int kAdditionalVisibleItemCount = 12;
static constexpr int kMaxConcurrentSceneTemplateRequests = 4;
static constexpr int kMaxConcurrentDetailThumbnailPrefetches = 2;
static constexpr int kLoadMoreLoadingIconSize = 24;
static constexpr int kLoadMoreLoadingContentSpacing = 20;
static constexpr int kLoadMoreLoadingTopSpacing = 38;
static constexpr int kLoadMoreLoadingBottomSpacing = 58;
// The flow layout already adds 15px between rows; account for it to keep the visual gaps exact.
static constexpr int kLoadMoreLoadingTopMargin = kLoadMoreLoadingTopSpacing - FLOW_V_SPACING;
static constexpr int kLoadMoreLoadingBottomMargin = kLoadMoreLoadingBottomSpacing - FLOW_V_SPACING;

static void configureSceneTemplateComboBox(QComboBox *comboBox)
{
	if (!comboBox)
		return;

	comboBox->setFixedSize(COMBO_BOX_WIDTH, COMBO_BOX_HEIGHT);
	if (auto *view = comboBox->view()) {
		view->setFixedWidth(COMBO_BOX_WIDTH);
		view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		if (auto *listView = qobject_cast<QListView *>(view)) {
			listView->setGridSize(QSize(COMBO_BOX_WIDTH, COMBO_BOX_HEIGHT));
			listView->setUniformItemSizes(true);
		}
	}

	const QSize itemSize(COMBO_BOX_WIDTH, COMBO_BOX_HEIGHT);
	for (int i = 0; i < comboBox->count(); ++i)
		comboBox->setItemData(i, itemSize, Qt::SizeHintRole);
}

// ─── SceneTemplateToast ────────────────────────────────────────────────────

SceneTemplateToast::SceneTemplateToast(QWidget *parent) : QFrame(parent), ui(new Ui::SceneTemplateToast)
{
	ui->setupUi(this);
	// Required for the #toastView background/border-radius rule in
	// SceneTemplateContainer.css to actually paint (same convention as
	// SceneTemplateMainSceneItem's WA_StyledBackground usage).
	setAttribute(Qt::WA_StyledBackground);
	ui->descLabel->setText(obs_module_text("SceneTemplate.Alert.Download.Failed"));
	ui->refreshBtn->setObjectName("refreshBtn");
	ui->closeBtn->setObjectName("closeBtn");
	ui->refreshBtn->setFlat(true);
	ui->refreshBtn->setFixedSize(16, 16);
	ui->closeBtn->setFlat(true);
	ui->closeBtn->setFixedSize(16, 16);
	const auto updateRefreshIcon = [this] {
		const auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
		const char *themeName = theme && theme->isLight() ? "Light" : "Dark";
		const auto loadRefreshPixmap = [themeName](const char *state) {
			const QByteArray path = QStringLiteral("resources/images/%1/scene-template/btn_refresh_%2.svg")
						.arg(QString::fromLatin1(themeName), QString::fromLatin1(state))
						.toUtf8();
			return loadModulePixmap(path.constData());
		};
		m_refreshIcon = QIcon();
		m_refreshIcon.addPixmap(loadRefreshPixmap("normal"), QIcon::Normal, QIcon::Off);
		m_refreshIcon.addPixmap(loadRefreshPixmap("hover"), QIcon::Active, QIcon::Off);
		m_refreshIcon.addPixmap(loadRefreshPixmap("click"), QIcon::Selected, QIcon::Off);
		if (!m_refreshLoadingHelper)
			ui->refreshBtn->setIcon(m_refreshIcon);
	};
	updateRefreshIcon();
	// Keep the idle refresh icon and loading spinner at the same size.
	ui->refreshBtn->setIconSize(QSize(16, 16));

	// Background (rgba(30, 30, 30, 0.95)) now comes from resources/css/SceneTemplateContainer.css's
	// #toastView rule, matching the PLSLiveInfo introduce_tip toast.

	auto createRefreshLoading = [this] {
		m_refreshLoadingHelper = std::make_unique<PLSLoadingAnimation>(loadingStyleForCurrentTheme(), [this](const QPixmap &pix) { ui->refreshBtn->setIcon(QIcon(pix)); });
	};

	connect(ui->refreshBtn, &QPushButton::clicked, this, [this, createRefreshLoading]() {
		ui->refreshBtn->setEnabled(false);
		// Original overlays a spinner (PLSLoadingView) on top of the button while disabled,
		// with no dedicated ":disabled" icon of its own. This plugin has no such overlay
		// widget yet, so reuse the existing frame-animation helper (already used elsewhere
		// in this file/SceneTemplateWidgets.cpp) to swap the button's own icon to the
		// spinner frames instead.
		createRefreshLoading();
		m_refreshLoadingHelper->start();
		emit refreshRequested();
	});

	connect(pls_event_bus(), &pls::EventBus::themeChanged, this, [this, createRefreshLoading, updateRefreshIcon]() {
		updateRefreshIcon();
		if (m_refreshLoadingHelper) {
			createRefreshLoading();
			m_refreshLoadingHelper->start();
		}
	});

	connect(ui->closeBtn, &QPushButton::clicked, this, &SceneTemplateToast::close);
}

void SceneTemplateToast::setRefreshing(bool refreshing)
{
	if (refreshing) {
		if (!ui->refreshBtn->isVisible())
			return;
		ui->refreshBtn->setEnabled(false);
		m_refreshLoadingHelper = std::make_unique<PLSLoadingAnimation>(loadingStyleForCurrentTheme(), [this](const QPixmap &pix) { ui->refreshBtn->setIcon(QIcon(pix)); });
		m_refreshLoadingHelper->start();
		return;
	}
	m_refreshLoadingHelper.reset();
	ui->refreshBtn->setIcon(m_refreshIcon);
	ui->refreshBtn->setEnabled(true);
}

SceneTemplateToast::~SceneTemplateToast()
{
	delete ui;
}

void SceneTemplateToast::customResize()
{
	if (auto *toastLayout = layout())
		toastLayout->activate();
	const int textWidth = ui->descLabel->width();
	int labelHeight = qMax(ui->descLabel->heightForWidth(textWidth), ui->descLabel->fontMetrics().lineSpacing());
	ui->descLabel->setFixedHeight(labelHeight);
	// Matches the original's #toastView { min-height: 105px; } floor.
	setFixedHeight(qMax(labelHeight + 35, 105));
}

// ─── SceneTemplateMainScene ────────────────────────────────────────────────

SceneTemplateMainScene::SceneTemplateMainScene(QWidget *parent) : QWidget(parent), ui(new Ui::SceneTemplateMainScene)
{
	ui->setupUi(this);
	ui->mainSceneTitle->setText(obs_module_text("SceneTemplate.Description"));
	initFlowLayout();
	connect(ui->scrollArea->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
		auto *scrollBar = ui->scrollArea->verticalScrollBar();
		if (scrollBar->maximum() > 0 && value >= scrollBar->maximum() - kLoadMoreScrollThreshold)
			loadMoreItems();
	});
	ui->scrollArea->viewport()->installEventFilter(this);
	connect(pls_event_bus(), &pls::EventBus::themeChanged, this, [this]() {
		if (m_pLoadMoreLoadingIcon)
			startLoadMoreLoadingAnimation();
	});

	configureSceneTemplateComboBox(ui->mainSceneComboBox);

	QTimer::singleShot(0, this, [this]() {
		configureSceneTemplateComboBox(ui->mainSceneComboBox);
	});

	connect(ui->mainSceneComboBox, &QComboBox::currentTextChanged, this, [this]() {
		updateSceneList();
	});

	// onItemResourcesDownloaded fires once per resource type, and onJsonDownloaded fires once whenever the
	// category JSON is refreshed -- both can end up re-rendering the same group's cards. A burst
	// of either (or both, interleaved) right after a group's first load would otherwise each
	// independently queue their own re-render, cascading into several redundant re-renders
	// instead of at most one. Route both through this shared debounce timer: each restart delays
	// the eventual refresh, so the whole burst collapses into a single call shortly after it
	// quiets down. The timeout handler below picks the lightest refresh path that's still
	// correct for what actually fired during the burst (see m_pendingFullRefresh).
	m_refreshDebounceTimer.setSingleShot(true);
	m_refreshDebounceTimer.setInterval(150);
	connect(&m_refreshDebounceTimer, &QTimer::timeout, this, [this]() {
		bool full = m_pendingFullRefresh;
		m_pendingFullRefresh = false;
		bool noGroupYet = ui->mainSceneComboBox->count() == 0;
		bool jsonNotOk = PLS_SCENE_TEMPLATE_RESOURCE->getJsonState() != pls::rsm::State::Ok;
		// Full rebuild is needed when the group list may have changed (onJsonDownloaded), when
		// there's no group loaded yet (first entry), or when the category JSON itself isn't Ok
		// (updateComboBoxList() has the loading/retry-overlay handling for those states that the
		// lightweight path below doesn't). Otherwise, a single item finishing download doesn't
		// change the group's item set/order, so just re-render the current group's cards in place.
		if (full || noGroupYet || jsonNotOk) {
			updateComboBoxList();
		} else {
			const QString groupId = ui->mainSceneComboBox->currentData().toString();
			if (!groupId.isEmpty())
				refreshItems(groupId);
		}
	});

	connect(PLS_SCENE_TEMPLATE_RESOURCE, &CategorySceneTemplate::onItemResourcesDownloaded, this,
		[this](const SceneTemplateItem &item, pls::rsm::ResourceType resourceType, pls::rsm::State state) {
			if (m_listSessionActive) {
				if (pls::rsm::contains(resourceType, pls::rsm::ResourceType::Thumbnail)) {
					if (state == pls::rsm::State::Ok)
						m_readyMainThumbnails.insert(item.itemId());
					else
						m_readyMainThumbnails.remove(item.itemId());
				}
				if (pls::rsm::contains(resourceType, pls::rsm::ResourceType::DetailThumbnails)) {
					if (state == pls::rsm::State::Ok)
						m_readyDetailThumbnails.insert(item.itemId());
					else
						m_readyDetailThumbnails.remove(item.itemId());
				}
			}
			if (!pls::rsm::contains(resourceType, pls::rsm::ResourceType::Thumbnail))
				return;
			PLS_INFO(MODULE_NAME, "scene template main thumbnail download completed: item=%s, result=%s", qUtf8Printable(item.itemId()),
				 state == pls::rsm::State::Ok ? "success" : "failed");
			if (!isVisible() || m_activeDemandDownloads.contains(item.itemId()))
				return;
			auto groupId = ui->mainSceneComboBox->currentData().toString();
			auto groups = item.groups();
			auto it = std::find_if(groups.begin(), groups.end(), [groupId](const pls::rsm::Group &g) { return groupId == g.groupId(); });
			if (it != groups.end())
				m_refreshDebounceTimer.start();
		});
	connect(PLS_SCENE_TEMPLATE_RESOURCE, &CategorySceneTemplate::onResourceSnapshotUpdated, this, [this]() {
		if (isVisible() && !m_bRefreshing)
			m_refreshDebounceTimer.start();
	});

	connect(PLS_SCENE_TEMPLATE_RESOURCE, &CategorySceneTemplate::onJsonDownloaded, this, [this] {
		m_readyMainThumbnails.clear();
		m_readyDetailThumbnails.clear();
		if (m_loadingCategoryMetadata)
			return;
		PLS_INFO(MODULE_NAME, "scene template metadata download completed");
		m_pendingFullRefresh = true;
		m_refreshDebounceTimer.start();
	});

	connect(PLS_SCENE_TEMPLATE_RESOURCE, &CategorySceneTemplate::onGroupDownloadFailed, this, [this](const QString &groupId) {
		if (ui->mainSceneComboBox->currentData().toString() == groupId)
			pls_async_call(this, [this]() { showResourceFailureToast(); });
	});

	updateComboBoxList();
	installEventFilter(this);
}

SceneTemplateMainScene::~SceneTemplateMainScene()
{
	hideLoading();
	hideLoadMoreLoading();
	delete ui;
}

void SceneTemplateMainScene::initFlowLayout()
{
	m_FlowLayout = new FlowLayout(nullptr, 0, FLOW_H_SPACING, FLOW_V_SPACING);
	m_FlowLayout->setItemRetainSizeWhenHidden(false);
	m_FlowLayout->setAlignment(Qt::AlignTop | Qt::AlignLeft);
	m_FlowLayout->setContentsMargins(FLOW_MARGIN_LEFT, FLOW_MARGIN_TOP, FLOW_MARGIN_RIGHT, FLOW_MARGIN_BOTTOM);
	ui->scrollAreaWidgetContents->setLayout(m_FlowLayout);
}

void SceneTemplateMainScene::showLoading(QWidget *parent, const char *loadingText)
{
	hideRetry();
	if (m_pWidgetLoadingBG && m_pWidgetLoadingBG->property("loadingText").toString() == loadingText)
		return;

	PLS_INFO(MODULE_NAME, "loading overlay shown: type=%s", loadingText);

	hideLoading();
	m_pWidgetLoadingBGParent = parent;

	auto *view = new PLSTextLoadingView(obs_module_text(loadingText), parent);
	m_pWidgetLoadingBG = view;
	view->setObjectName("loadingBG");
	view->setGeometry(0, getMarginTopAndBottom(), width(), height() - getMarginTopAndBottom());
	view->setProperty("loadingText", loadingText);
	view->show();
}

void SceneTemplateMainScene::hideLoading()
{
	m_pWidgetLoadingBGParent = nullptr;
	if (!m_pWidgetLoadingBG)
		return;

	PLS_INFO(MODULE_NAME, "loading overlay hidden");
	delete m_pWidgetLoadingBG;
	m_pWidgetLoadingBG = nullptr;
}

void SceneTemplateMainScene::showLoadMoreLoading()
{
	if (m_pWidgetLoadMoreLoading)
		return;
	auto *scrollBar = ui->scrollArea->verticalScrollBar();
	const int initialScrollValue = scrollBar->value();
	const bool wasAtBottom = scrollBar->maximum() > 0 && initialScrollValue >= scrollBar->maximum() - kLoadMoreScrollThreshold;

	auto *loadingWidget = new QWidget(ui->scrollAreaWidgetContents);
	loadingWidget->setObjectName("loadMoreLoading");
	auto *icon = new QLabel(loadingWidget);
	icon->setFixedSize(kLoadMoreLoadingIconSize, kLoadMoreLoadingIconSize);
	icon->setAlignment(Qt::AlignCenter);
	m_pLoadMoreLoadingIcon = icon;
	auto *text = new QLabel(QString::fromUtf8(obs_module_text("SceneTemplate.Label.LoadingMore")), loadingWidget);
	text->setAlignment(Qt::AlignCenter);
	text->setWordWrap(false);
	text->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
	text->setFixedHeight(text->sizeHint().height());
	auto *layout = new QVBoxLayout(loadingWidget);
	layout->setContentsMargins(0, kLoadMoreLoadingTopMargin, 0, kLoadMoreLoadingBottomMargin);
	layout->setSpacing(kLoadMoreLoadingContentSpacing);
	layout->addWidget(icon, 0, Qt::AlignHCenter);
	layout->addWidget(text, 0, Qt::AlignHCenter);
	m_pWidgetLoadMoreLoading = loadingWidget;
	m_FlowLayout->addWidget(loadingWidget);
	updateLoadMoreLoadingWidth();
	loadingWidget->show();
	startLoadMoreLoadingAnimation();
	activateFlowLayout();
	if (!wasAtBottom)
		return;

	QPointer<QWidget> loadingWidgetGuard = loadingWidget;
	QTimer::singleShot(0, this, [this, loadingWidgetGuard, initialScrollValue]() {
		auto *currentScrollBar = ui->scrollArea->verticalScrollBar();
		if (!loadingWidgetGuard || m_pWidgetLoadMoreLoading.data() != loadingWidgetGuard.data() || currentScrollBar->value() != initialScrollValue)
			return;

		ui->scrollArea->ensureWidgetVisible(loadingWidgetGuard.data(), 0, 0);
	});
}

void SceneTemplateMainScene::hideLoadMoreLoading()
{
	if (!m_pWidgetLoadMoreLoading)
		return;

	auto *loadingWidget = m_pWidgetLoadMoreLoading.data();
	m_pWidgetLoadMoreLoading = nullptr;
	m_loadMoreLoadingAnimation.reset();
	m_pLoadMoreLoadingIcon = nullptr;
	const int index = m_FlowLayout->indexOf(loadingWidget);
	if (index >= 0)
		delete m_FlowLayout->takeAt(index);
	delete loadingWidget;
	activateFlowLayout();
}

void SceneTemplateMainScene::startLoadMoreLoadingAnimation()
{
	if (!m_pLoadMoreLoadingIcon)
		return;

	m_loadMoreLoadingAnimation.reset();
	m_loadMoreLoadingAnimation = std::make_unique<PLSLoadingAnimation>(loadingStyleForCurrentTheme(), QSize(kLoadMoreLoadingIconSize, kLoadMoreLoadingIconSize), [this](const QPixmap &pixmap) {
		if (m_pLoadMoreLoadingIcon)
			m_pLoadMoreLoadingIcon->setPixmap(pixmap);
	});
	m_loadMoreLoadingAnimation->start();
}

void SceneTemplateMainScene::updateLoadMoreLoadingWidth()
{
	if (!m_pWidgetLoadMoreLoading)
		return;

	// The contents width can remain at the old minimum while this fixed-width row is visible.
	const int width = qMax(1, ui->scrollArea->viewport()->width() - FLOW_MARGIN_LEFT - FLOW_MARGIN_RIGHT);
	if (m_pWidgetLoadMoreLoading->width() == width)
		return;

	m_pWidgetLoadMoreLoading->setFixedWidth(width);
	activateFlowLayout();
}

void SceneTemplateMainScene::updateComboBoxList()
{
	auto state = PLS_SCENE_TEMPLATE_RESOURCE->getJsonState();
	if (state == pls::rsm::State::Initialized || state == pls::rsm::State::Downloading) {
		showLoading(this);
		return;
	} else if (state == pls::rsm::State::Failed) {
		hideLoading();
		showRetry();
		return;
	}

	// Nothing displayed yet (e.g. first entry with an already-Ok resource state): keep loading
	// visible while groups are fetched, so the page is never blank. updateSceneList()/refreshItems()
	// will hideLoading()/showRetry() appropriately once the fetch resolves.
	if (m_FlowLayout->count() == 0)
		showLoading(this);

	PLS_SCENE_TEMPLATE_RESOURCE->getGroups(this, [this](const std::list<pls::rsm::Group> &groups) {
		pls_async_call(this, [this, groups]() {
			const QString previousGroupId = ui->mainSceneComboBox->currentData().toString();
			ui->mainSceneComboBox->blockSignals(true);
			ui->mainSceneComboBox->clear();
			int restoreIndex = -1;
			for (const auto &group : groups) {
				ui->mainSceneComboBox->addItem(obs_module_text(group.groupId().toUtf8().constData()), group.groupId());
				if (restoreIndex < 0 && group.groupId() == previousGroupId)
					restoreIndex = ui->mainSceneComboBox->count() - 1;
			}
			if (restoreIndex >= 0)
				ui->mainSceneComboBox->setCurrentIndex(restoreIndex);
			configureSceneTemplateComboBox(ui->mainSceneComboBox);
			updateSceneList();
			ui->mainSceneComboBox->blockSignals(false);
		});
	});
}

void SceneTemplateMainScene::showMainSceneView()
{
	m_sceneOpenTimer.start();
	m_firstBatchTimingPending = true;

	const QString groupId = ui->mainSceneComboBox->currentData().toString();
	PLS_INFO(MODULE_NAME, "showMainSceneView: layoutCount=%d, comboCount=%d, currentGroup=%s, refreshing=%d", m_FlowLayout->count(), ui->mainSceneComboBox->count(), qUtf8Printable(groupId),
		 m_bRefreshing);
	if (m_loadingCategoryMetadata)
		return;

	if (PLS_SCENE_TEMPLATE_RESOURCE->getJsonState() != pls::rsm::State::Ok || groupId.isEmpty())
		showLoading(this);
	m_loadingCategoryMetadata = true;
	pls::rsm::getResourceManager()->loadCategoryMetadata(PLS_RSM_CID_SCENE_TEMPLATES_V2, this, [this](bool ok) {
		m_loadingCategoryMetadata = false;
		if (!ok) {
			hideLoading();
			showRetry();
			return;
		}
		updateComboBoxList();
	});
}

void SceneTemplateMainScene::beginListSession()
{
	m_listSessionActive = true;
	m_readyMainThumbnails.clear();
	m_readyDetailThumbnails.clear();
	m_resourceToastShown = false;
	if (m_toast)
		m_toast->hide();
}

void SceneTemplateMainScene::endListSession()
{
	m_listSessionActive = false;
	m_pendingDetailThumbnailPrefetches.clear();
}

void SceneTemplateMainScene::refreshFirstPageResources()
{
	if (!m_listSessionActive)
		return;

	const int itemCount = qMin(kSceneTemplateInitialVisibleItemCount, m_FlowLayout->count());
	for (int i = 0; i < itemCount; ++i) {
		auto *sceneItem = qobject_cast<SceneTemplateMainSceneItem *>(m_FlowLayout->itemAt(i)->widget());
		if (!sceneItem)
			continue;

		const auto itemId = sceneItem->getItem().itemId();
		if (itemId.isEmpty() || m_readyMainThumbnails.contains(itemId) || m_activeDemandDownloads.contains(itemId))
			continue;

		PLS_SCENE_TEMPLATE_RESOURCE->downloadItem(itemId, pls::rsm::ResourceType::Thumbnail, this, [this](pls::rsm::Item item, pls::rsm::State state) {
			if (state != pls::rsm::State::Ok || !item) {
				showResourceFailureToast();
			}
		});
	}
}

bool SceneTemplateMainScene::eventFilter(QObject *watcher, QEvent *event)
{
	if (watcher == ui->scrollArea->viewport() && event->type() == QEvent::Resize) {
		updateLoadMoreLoadingWidth();
	} else if (watcher == this && event->type() == QEvent::Resize) {
		if (m_pWidgetLoadingBG)
			m_pWidgetLoadingBG->setGeometry(0, getMarginTopAndBottom(), width(), height() - getMarginTopAndBottom());
		updateLoadMoreLoadingWidth();
		if (m_pWidgetRetryContainer)
			m_pWidgetRetryContainer->setGeometry(0, getMarginTopAndBottom(), width(), height() - getMarginTopAndBottom());
		if (m_toast) {
			m_toast->setGeometry(width() - m_toast->width() - 20, 20, m_toast->width(), m_toast->height());
			m_toast->customResize();
		}
	} else if (watcher == this && event->type() == QEvent::StyleChange) {
		QTimer::singleShot(0, this, [this]() {
			configureSceneTemplateComboBox(ui->mainSceneComboBox);
		});
	}
	return QWidget::eventFilter(watcher, event);
}

void SceneTemplateMainScene::updateSceneList()
{
	const QString groupId = ui->mainSceneComboBox->currentData().toString();
	showLoading(this);
	hideRetry();
	hideLoadMoreLoading();

	QLayoutItem *item = nullptr;
	while ((item = m_FlowLayout->takeAt(0))) {
		if (auto *widget = item->widget()) {
			// Stop this card's hover controls/timers before it sits hidden in m_mapItems
			// awaiting reuse.
			if (auto *sceneItem = qobject_cast<SceneTemplateMainSceneItem *>(widget))
				sceneItem->resetVisualState();
			widget->hide();
		}
		delete item; // takeAt() transfers ownership of the QLayoutItem (not the widget) to us.
	}
	// Invalidate any in-flight refreshItemsBatch() chain: it captured the previous groupId's
	// items and would otherwise keep appending them into the layout just cleared above.
	++m_refreshGeneration;
	m_visibleItemLimit = kSceneTemplateInitialVisibleItemCount;
	m_currentRefreshState.reset();
	m_pendingDetailThumbnailPrefetches.clear();
	ui->scrollArea->verticalScrollBar()->setValue(0);
	activateFlowLayout();

	if (groupId.isEmpty()) {
		hideLoading();
		showRetry();
		return;
	}
	refreshItems(groupId);
}

void SceneTemplateMainScene::activateFlowLayout()
{
	if (!m_FlowLayout)
		return;
	m_FlowLayout->invalidate();
	ui->scrollAreaWidgetContents->updateGeometry();
	m_FlowLayout->activate();
	ui->scrollAreaWidgetContents->update();
}

void SceneTemplateMainScene::refreshItems(const QString &groupId)
{
	PLS_INFO(MODULE_NAME, "scene template refresh requested: group=%s, generation=%d, layout_count=%d, refreshing=%s", qUtf8Printable(groupId), m_refreshGeneration, m_FlowLayout->count(),
		 m_bRefreshing ? "true" : "false");

	// Short-circuit before the async getGroup() round-trip when a refresh is already in
	// progress: main-thumbnail resource completions may arrive in a burst, so multiple refresh calls
	// (common right after a group's first load) can call refreshItems() many times in a row.
	// Without this early check, every one of those calls would still kick off its own getGroup()
	// request only to be discarded once its callback finally ran and saw m_bRefreshing==true --
	// wasted round-trips that, once refreshItemsBatch() started yielding between batches, had
	// more opportunities to interleave and measurably extend how long the loading state was shown.
	if (m_bRefreshing) {
		PLS_INFO(MODULE_NAME, "scene template refresh deferred: group=%s, generation=%d", qUtf8Printable(groupId), m_refreshGeneration);
		m_refreshPending = true;
		m_pendingGroupId = groupId;
		return;
	}

	const int requestGeneration = m_refreshGeneration;
	PLS_SCENE_TEMPLATE_RESOURCE->getGroup(groupId, this, [this, groupId, requestGeneration](pls::rsm::Group group) {
		if (requestGeneration != m_refreshGeneration) {
			PLS_INFO(MODULE_NAME, "scene template refresh discarded: group=%s, request_generation=%d, current_generation=%d", qUtf8Printable(groupId), requestGeneration,
				 m_refreshGeneration);
			return;
		}
		if (!group) {
			PLS_WARN(MODULE_NAME, "scene template group not found: group=%s", qUtf8Printable(groupId));
			hideLoading();
			showRetry();
			if (!m_bRefreshing)
				finishRefreshing();
			return;
		}
		if (m_bRefreshing) {
			PLS_INFO(MODULE_NAME, "scene template refresh deferred after group load: group=%s, request_generation=%d", qUtf8Printable(groupId), requestGeneration);
			m_refreshPending = true;
			m_pendingGroupId = groupId;
			return;
		}
		m_bRefreshing = true;
		auto state = std::make_shared<RefreshBatchState>();
		state->groupId = groupId;
		state->items = group.items();
		state->items.sort([groupId](const pls::rsm::Item &a, const pls::rsm::Item &b) {
			return PLS_SCENE_TEMPLATE_RESOURCE->getOrder(groupId, a.itemId()) < PLS_SCENE_TEMPLATE_RESOURCE->getOrder(groupId, b.itemId());
		});
		state->it = state->items.begin();
		state->displayLimit = m_visibleItemLimit;
		state->generation = requestGeneration;
		m_currentRefreshState = state;
		if (!pls::NetworkState::instance()->isAvailable() && m_FlowLayout->count() == 0) {
			std::vector<QString> initialItemIds;
			initialItemIds.reserve(static_cast<size_t>(state->displayLimit));
			for (const auto &item : state->items) {
				initialItemIds.push_back(item.itemId());
				if (static_cast<int>(initialItemIds.size()) >= state->displayLimit)
					break;
			}

			state->initialThumbnailCacheChecksRemaining = static_cast<int>(initialItemIds.size());
			if (initialItemIds.empty())
				state->initialThumbnailToastState = RefreshBatchState::InitialThumbnailToastState::SuppressToast;
			else
				state->initialThumbnailToastState = RefreshBatchState::InitialThumbnailToastState::CheckingCache;
			for (const auto &itemId : initialItemIds) {
				pls::rsm::getResourceManager()->checkItem(
					PLS_RSM_CID_SCENE_TEMPLATES_V2, itemId, this, [this, state](pls::rsm::Item, bool cached) {
						if (state->generation != m_refreshGeneration)
							return;
						if (cached) {
							if (state->initialThumbnailToastState == RefreshBatchState::InitialThumbnailToastState::FailurePending)
								showResourceFailureToast();
							if (state->initialThumbnailToastState == RefreshBatchState::InitialThumbnailToastState::CheckingCache ||
							    state->initialThumbnailToastState == RefreshBatchState::InitialThumbnailToastState::FailurePending)
								state->initialThumbnailToastState = RefreshBatchState::InitialThumbnailToastState::ShowOnFailure;
						}
						--state->initialThumbnailCacheChecksRemaining;
						if (state->initialThumbnailCacheChecksRemaining == 0 &&
						    (state->initialThumbnailToastState == RefreshBatchState::InitialThumbnailToastState::CheckingCache ||
						     state->initialThumbnailToastState == RefreshBatchState::InitialThumbnailToastState::FailurePending))
							state->initialThumbnailToastState = RefreshBatchState::InitialThumbnailToastState::SuppressToast;
					},
					pls::rsm::ResourceType::Thumbnail);
			}
		}
		refreshItemsBatch(groupId, state);
	});
}

void SceneTemplateMainScene::refreshItemsBatch(const QString &groupId, const std::shared_ptr<RefreshBatchState> &state)
{
	if (state->generation != m_refreshGeneration) {
		// updateSceneList() cleared the layout for a newer selection while this batch was
		// still yielding between chunks; stop appending this now-stale groupId's items instead
		// of mixing them with whatever the new selection renders into the cleared layout.
		if (state->activeDownloadCount == 0 && !m_currentRefreshState)
			finishRefreshing();
		return;
	}

	if (state->iIndex >= state->displayLimit) {
		finishRefreshing();
		return;
	}
	if (state->batchTargetCount <= state->iIndex)
		state->batchTargetCount = state->displayLimit;

	const int batchItemCount = state->batchTargetCount - state->iIndex;
	// Run main-thumbnail download/check pipelines concurrently, but keep their results buffered until
	// this visible batch is complete so the UI still creates its cards together in display order.
	while (state->activeDownloadCount < kMaxConcurrentSceneTemplateRequests && state->batchIssuedCount < batchItemCount) {
		if (state->it == state->items.end())
			break;

		ActiveDemandDownload request;
		request.state = state;
		request.item = *state->it;
		request.orderIndex = state->iIndex + state->batchIssuedCount;
		request.resourceTypes = pls::rsm::ResourceType::Thumbnail;
		request.timer.start();
		++state->it;
		++state->batchIssuedCount;
		pls::rsm::State thumbnailState = pls::rsm::State::Initialized;
		if (m_readyMainThumbnails.contains(request.item.itemId()) ||
		    (PLS_SCENE_TEMPLATE_RESOURCE->takePrevalidatedThumbnailState(SceneTemplateItem(request.item), thumbnailState) && thumbnailState == pls::rsm::State::Ok)) {
			m_readyMainThumbnails.insert(request.item.itemId());
			state->pendingItems.push_back({request.item, true, 0, 0, request.orderIndex});
			enqueueDetailThumbnailPrefetch(request.item.itemId());
			PLS_INFO(MODULE_NAME, "scene template thumbnail validation reused: item=%s", qUtf8Printable(request.item.itemId()));
			continue;
		}
		++state->activeDownloadCount;
		m_activeDemandDownloads.insert(request.item.itemId(), request);
		PLS_SCENE_TEMPLATE_RESOURCE->downloadItem(
			request.item.itemId(), request.resourceTypes, this, [this, request](pls::rsm::Item, pls::rsm::State downloadState) {
				auto iter = m_activeDemandDownloads.find(request.item.itemId());
				if (iter != m_activeDemandDownloads.end() && iter->state == request.state && iter->orderIndex == request.orderIndex &&
				    iter->resourceTypes == request.resourceTypes)
					m_activeDemandDownloads.erase(iter);

				auto refreshState = request.state;
				if (refreshState->generation != m_refreshGeneration) {
					--refreshState->activeDownloadCount;
					if (refreshState->activeDownloadCount == 0 && !m_currentRefreshState)
						finishRefreshing();
					return;
				}

				const qint64 downloadDurationMs = request.timer.elapsed();
				pls::rsm::State thumbnailState = pls::rsm::State::Initialized;
				if (PLS_SCENE_TEMPLATE_RESOURCE->takePrevalidatedThumbnailState(SceneTemplateItem(request.item), thumbnailState)) {
					onItemCheckCompleted(refreshState->groupId, refreshState, request.item, thumbnailState == pls::rsm::State::Ok, downloadDurationMs, 0, request.orderIndex);
					PLS_INFO(MODULE_NAME, "scene template per-type thumbnail validation reused: item=%s, thumbnail_state=%s, download_state=%s",
						 qUtf8Printable(request.item.itemId()), pls_enum_2_string(thumbnailState).constData(), pls_enum_2_string(downloadState).constData());
					return;
				}
				QElapsedTimer checkTimer;
				checkTimer.start();
				pls::rsm::getResourceManager()->checkItem(
					PLS_RSM_CID_SCENE_TEMPLATES_V2, request.item.itemId(), this,
					[this, refreshState, request, downloadDurationMs, checkTimer](pls::rsm::Item, bool checkOk) {
						onItemCheckCompleted(refreshState->groupId, refreshState, request.item, checkOk, downloadDurationMs, checkTimer.elapsed(), request.orderIndex);
					},
					pls::rsm::ResourceType::Thumbnail);
				PLS_INFO(MODULE_NAME, "scene template main thumbnail completed: item=%s, state=%s", qUtf8Printable(request.item.itemId()),
					 pls_enum_2_string(downloadState).constData());
			});
	}

	if (state->activeDownloadCount > 0)
		return;

	if (state->pendingItems.empty() && state->it == state->items.end()) {
		m_currentRefreshState.reset();
		if (m_firstBatchTimingPending && state->iIndex > 0) {
			PLS_INFO(MODULE_NAME, "scene template first item batch created: group=%s, item_count=%d, target_count=%d, open_to_first_batch_ms=%lld", qUtf8Printable(groupId), state->iIndex,
				 kSceneTemplateInitialVisibleItemCount, static_cast<long long>(m_sceneOpenTimer.isValid() ? m_sceneOpenTimer.elapsed() : -1));
			m_firstBatchTimingPending = false;
		}
		hideLoading();
		if (state->iIndex == 0) {
			PLS_WARN(MODULE_NAME, "scene template group has no visible items: group=%s", qUtf8Printable(groupId));
			showRetry();
		}
		finishRefreshing();
		return;
	}

	if (static_cast<int>(state->pendingItems.size()) >= batchItemCount || state->it == state->items.end())
		createPendingItemsBatch(groupId, state);
}

void SceneTemplateMainScene::onItemCheckCompleted(const QString &groupId, const std::shared_ptr<RefreshBatchState> &state, const pls::rsm::Item &item, bool ok, qint64 downloadDurationMs,
								 qint64 checkDurationMs, int orderIndex)
{
	--state->activeDownloadCount;
	if (state->generation != m_refreshGeneration) {
		if (state->activeDownloadCount == 0 && !m_currentRefreshState)
			finishRefreshing();
		return;
	}

	state->pendingItems.push_back({item, ok, downloadDurationMs, checkDurationMs, orderIndex});
	if (!ok) {
		if (m_refreshingVisibleItems)
			m_refreshHasFailure = true;
		if (state->iIndex == 0) {
			switch (state->initialThumbnailToastState) {
			case RefreshBatchState::InitialThumbnailToastState::CheckingCache:
				state->initialThumbnailToastState = RefreshBatchState::InitialThumbnailToastState::FailurePending;
				break;
			case RefreshBatchState::InitialThumbnailToastState::FailurePending:
			case RefreshBatchState::InitialThumbnailToastState::SuppressToast:
				break;
			case RefreshBatchState::InitialThumbnailToastState::NotNeeded:
			case RefreshBatchState::InitialThumbnailToastState::ShowOnFailure:
				showResourceFailureToast();
				state->initialThumbnailToastState = RefreshBatchState::InitialThumbnailToastState::ShowOnFailure;
				break;
			}
		} else {
			showResourceFailureToast();
		}
	} else {
		m_readyMainThumbnails.insert(item.itemId());
		if (state->iIndex == 0) {
			if (state->initialThumbnailToastState == RefreshBatchState::InitialThumbnailToastState::FailurePending)
				showResourceFailureToast();
			state->initialThumbnailToastState = RefreshBatchState::InitialThumbnailToastState::ShowOnFailure;
		}
		enqueueDetailThumbnailPrefetch(item.itemId());
	}
	pls_async_call(this, [this, groupId, state]() { refreshItemsBatch(groupId, state); });
}

void SceneTemplateMainScene::createPendingItemsBatch(const QString &groupId, const std::shared_ptr<RefreshBatchState> &state)
{
	std::sort(state->pendingItems.begin(), state->pendingItems.end(), [](const auto &a, const auto &b) { return a.orderIndex < b.orderIndex; });
	if (state->iIndex == 0 && !state->pendingItems.empty() &&
	    std::none_of(state->pendingItems.begin(), state->pendingItems.end(), [](const auto &item) { return item.ok; })) {
		PLS_WARN(MODULE_NAME, "scene template initial batch failed completely: group=%s, item_count=%d", qUtf8Printable(groupId),
			 static_cast<int>(state->pendingItems.size()));
		state->pendingItems.clear();
		m_currentRefreshState.reset();
		hideLoading();
		showRetry();
		finishRefreshing();
		return;
	}

	auto *loadMoreWidget = m_pWidgetLoadMoreLoading.data();
	const int loadMoreWidgetIndex = loadMoreWidget ? m_FlowLayout->indexOf(loadMoreWidget) : -1;
	if (loadMoreWidgetIndex >= 0)
		delete m_FlowLayout->takeAt(loadMoreWidgetIndex);

	bool layoutChanged = false;
	for (const auto &checkedItem : state->pendingItems) {
		QElapsedTimer itemCreationTimer;
		itemCreationTimer.start();
		SceneTemplateMainSceneItem *itemWidget = nullptr;
		const auto itemId = checkedItem.item.itemId();
		if (auto iter = m_mapItems.find(itemId); iter != m_mapItems.end()) {
			itemWidget = *iter;
		} else {
			itemWidget = new SceneTemplateMainSceneItem();
			m_mapItems.insert(itemId, itemWidget);
			itemWidget->setObjectName("SceneTemplateMainSceneItem");
			connect(itemWidget, &SceneTemplateMainSceneItem::detailRequested, this, &SceneTemplateMainScene::detailRequested);
			connect(itemWidget, &SceneTemplateMainSceneItem::installRequested, PLS_SCENE_TEMPLATE_MEDIA_MANAGE, &SceneTemplateMediaManage::installRequested);
		}

		if (m_FlowLayout->indexOf(itemWidget) < 0) {
			m_FlowLayout->addWidget(itemWidget);
			layoutChanged = true;
		} else if (itemWidget->isHidden()) {
			layoutChanged = true;
		}
		itemWidget->updateUI(PLS_SCENE_TEMPLATE_RESOURCE->makeItem(checkedItem.item, checkedItem.ok));
		itemWidget->show();
		++state->iIndex;
		PLS_INFO(MODULE_NAME,
			 "scene template item ready after batch check: group=%s, item=%s, index=%d, check_result=%s, download_duration_ms=%lld, check_duration_ms=%lld, create_duration_ms=%lld, elapsed_since_open_ms=%lld",
			 qUtf8Printable(groupId), qUtf8Printable(itemId), state->iIndex, checkedItem.ok ? "success" : "failed", static_cast<long long>(checkedItem.downloadDurationMs),
			 static_cast<long long>(checkedItem.checkDurationMs), static_cast<long long>(itemCreationTimer.elapsed()), static_cast<long long>(m_sceneOpenTimer.isValid() ? m_sceneOpenTimer.elapsed() : -1));
	}
	// Keep the loading row after newly appended cards in the flow layout.
	if (loadMoreWidgetIndex >= 0) {
		m_FlowLayout->addWidget(loadMoreWidget);
		layoutChanged = true;
	}
	state->pendingItems.clear();
	state->batchTargetCount = 0;
	state->batchIssuedCount = 0;
	if (layoutChanged)
		activateFlowLayout();
	hideLoading();
	hideRetry();

	if (m_firstBatchTimingPending && (state->iIndex >= kSceneTemplateInitialVisibleItemCount || (state->it == state->items.end() && state->iIndex > 0))) {
		PLS_INFO(MODULE_NAME, "scene template first item batch created: group=%s, item_count=%d, target_count=%d, open_to_first_batch_ms=%lld", qUtf8Printable(groupId), state->iIndex,
			 kSceneTemplateInitialVisibleItemCount, static_cast<long long>(m_sceneOpenTimer.elapsed()));
		m_firstBatchTimingPending = false;
	}

	if (state->it != state->items.end() && state->iIndex >= state->displayLimit && m_visibleItemLimit > state->displayLimit)
		state->displayLimit = m_visibleItemLimit;
	if (state->it != state->items.end() && state->iIndex < state->displayLimit) {
		pls_async_call(this, [this, groupId, state]() { refreshItemsBatch(groupId, state); });
		return;
	}

	if (state->it == state->items.end())
		m_currentRefreshState.reset();
	finishRefreshing();
}

void SceneTemplateMainScene::enqueueDetailThumbnailPrefetch(const QString &itemId)
{
	if (itemId.isEmpty() || m_readyDetailThumbnails.contains(itemId) || m_activeDetailThumbnailPrefetches.contains(itemId) || m_pendingDetailThumbnailPrefetches.contains(itemId))
		return;

	m_pendingDetailThumbnailPrefetches.append(itemId);
	startDetailThumbnailPrefetches();
}

void SceneTemplateMainScene::startDetailThumbnailPrefetches()
{
	if (!m_listSessionActive || m_bRefreshing)
		return;

	while (m_activeDetailThumbnailPrefetches.size() < kMaxConcurrentDetailThumbnailPrefetches && !m_pendingDetailThumbnailPrefetches.isEmpty()) {
		const auto itemId = m_pendingDetailThumbnailPrefetches.takeFirst();
		if (m_readyDetailThumbnails.contains(itemId) || m_activeDetailThumbnailPrefetches.contains(itemId))
			continue;

		m_activeDetailThumbnailPrefetches.insert(itemId);
		PLS_SCENE_TEMPLATE_RESOURCE->downloadItem(itemId, pls::rsm::ResourceType::DetailThumbnails, this, [this, itemId](pls::rsm::Item, pls::rsm::State) {
			m_activeDetailThumbnailPrefetches.remove(itemId);
			startDetailThumbnailPrefetches();
		});
	}
}

void SceneTemplateMainScene::loadMoreItems()
{
	if (!m_currentRefreshState || m_currentRefreshState->it == m_currentRefreshState->items.end())
		return;
	// Reaching the visible loading row again must not queue another batch.
	if (m_pWidgetLoadMoreLoading)
		return;
	showLoadMoreLoading();

	if (m_bRefreshing) {
		m_currentRefreshState->loadMorePending = true;
		return;
	}

	m_visibleItemLimit += kAdditionalVisibleItemCount;
	m_currentRefreshState->displayLimit = m_visibleItemLimit;

	m_bRefreshing = true;
	refreshItemsBatch(m_currentRefreshState->groupId, m_currentRefreshState);
}

void SceneTemplateMainScene::finishRefreshing()
{
	if (m_currentRefreshState && m_currentRefreshState->loadMorePending && m_currentRefreshState->it != m_currentRefreshState->items.end()) {
		const auto state = m_currentRefreshState;
		state->loadMorePending = false;
		m_visibleItemLimit += kAdditionalVisibleItemCount;
		state->displayLimit = m_visibleItemLimit;
		m_bRefreshing = true;
		pls_async_call(this, [this, state]() { refreshItemsBatch(state->groupId, state); });
		return;
	}

	m_bRefreshing = false;
	const bool visibleRangeChecked = !m_currentRefreshState ||
						 (m_currentRefreshState->activeDownloadCount == 0 && m_currentRefreshState->pendingItems.empty() &&
						  (m_currentRefreshState->iIndex >= m_currentRefreshState->displayLimit || m_currentRefreshState->it == m_currentRefreshState->items.end()));
	if (m_refreshingVisibleItems && visibleRangeChecked && m_activeDemandDownloads.isEmpty()) {
		m_refreshingVisibleItems = false;
		if (m_toast) {
			m_toast->setRefreshing(false);
			if (!m_refreshHasFailure)
				m_toast->hide();
		}
		m_refreshHasFailure = false;
	}
	bool needAgain = m_refreshPending;
	QString pendingGid = m_pendingGroupId;
	m_refreshPending = false;
	m_pendingGroupId.clear();
	if (needAgain && !pendingGid.isEmpty())
		pls_async_call(this, [this, pendingGid]() { refreshItems(pendingGid); });
	else {
		hideLoadMoreLoading();
		startDetailThumbnailPrefetches();
	}
}

void SceneTemplateMainScene::showRetry()
{
	PLS_INFO(MODULE_NAME, "scene template retry view shown");

	// Retry and loading must never be shown at the same time.
	hideLoading();
	hideLoadMoreLoading();

	if (m_toast)
		m_toast->hide();

	if (!m_pWidgetRetryContainer) {
		m_pWidgetRetryContainer = new QWidget(this);
		m_pWidgetRetryContainer->setGeometry(0, getMarginTopAndBottom(), width(), height() - getMarginTopAndBottom());

		auto *layout = new QVBoxLayout(m_pWidgetRetryContainer);
		layout->setSpacing(22);
		layout->addStretch();

		auto *imageRetrying = new QLabel(m_pWidgetRetryContainer);
		imageRetrying->setFixedSize(90, 90);
		QPixmap iconPix = loadModulePixmap("resources/images/Dark/scene-template/ic_prism.png");
		if (!iconPix.isNull())
			imageRetrying->setPixmap(iconPix.scaled(90, 90, Qt::KeepAspectRatio, Qt::SmoothTransformation));
		imageRetrying->setScaledContents(true);
		layout->addWidget(imageRetrying, 0, Qt::AlignCenter);

		auto *labelRetrying = new QLabel(obs_module_text("SceneTemplate.Label.Retry"), m_pWidgetRetryContainer);
		labelRetrying->setObjectName("labelRetry");
		labelRetrying->setAlignment(Qt::AlignCenter);
		layout->addWidget(labelRetrying, 0, Qt::AlignCenter);

		auto *buttonRetrying = new QPushButton(obs_module_text("SceneTemplate.Button.Retry"), m_pWidgetRetryContainer);
		buttonRetrying->setObjectName("buttonRetry");
		buttonRetrying->setMinimumSize(108, 25);
		layout->addWidget(buttonRetrying, 0, Qt::AlignCenter);
		layout->addSpacing(90);
		layout->addStretch();

		connect(buttonRetrying, &QPushButton::clicked, this, [this] {
			if (!pls::NetworkState::instance()->isAvailable()) {
				sceneTemplateAlertView(this, obs_module_text("Alert.title"), obs_module_text("SceneTemplate.Alert.Network.Unavailable"), {{QDialogButtonBox::Ok, QObject::tr("OK")}},
					       QDialogButtonBox::Ok);
				return;
			}
			if (m_loadingCategoryMetadata)
				return;

			showLoading(this);
			hideRetry();
			m_loadingCategoryMetadata = true;
			pls::rsm::getResourceManager()->loadCategoryMetadata(PLS_RSM_CID_SCENE_TEMPLATES_V2, this, [this](bool ok) {
				m_loadingCategoryMetadata = false;
				if (!ok) {
					hideLoading();
					showRetry();
					return;
				}
				updateComboBoxList();
			});
		});
	}

	m_pWidgetRetryContainer->show();
}

void SceneTemplateMainScene::hideRetry()
{
	if (m_pWidgetRetryContainer)
		m_pWidgetRetryContainer->hide();
}

void SceneTemplateMainScene::showToast()
{
	if (m_pWidgetRetryContainer && m_pWidgetRetryContainer->isVisible()) {
		if (m_toast)
			m_toast->hide();
		return;
	}

	if (!m_toast) {
		m_toast = new SceneTemplateToast(this);
		m_toast->setObjectName("toastView");
		connect(m_toast, &SceneTemplateToast::refreshRequested, this, [this]() {
			const QString groupId = ui->mainSceneComboBox->currentData().toString();
			if (groupId.isEmpty() || m_refreshingVisibleItems)
				return;
			m_refreshingVisibleItems = true;
			m_refreshHasFailure = false;
			m_toast->setRefreshing(true);
			refreshItems(groupId);
		});
	}

	pls_async_call(this, [this]() {
		m_toast->setGeometry(width() - m_toast->width() - 20, 20, m_toast->width(), m_toast->height());
		m_toast->show();
		m_toast->customResize();
	});
}

void SceneTemplateMainScene::showResourceFailureToast()
{
	if (!m_listSessionActive || m_resourceToastShown)
		return;
	m_resourceToastShown = true;
	showToast();
}

int SceneTemplateMainScene::getMarginTopAndBottom()
{
	if (m_toast && m_toast->isVisible())
		return std::max(95 + ui->mainSceneTitle->height(), 20 + m_toast->height());
	return 95 + ui->mainSceneTitle->height();
}
