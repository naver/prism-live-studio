/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once
#include <QWidget>
#include <QFrame>
#include <QElapsedTimer>
#include <QIcon>
#include <QMap>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <list>
#include <memory>
#include <vector>

#include <FlowLayout.h>
#include "PLSSceneTemplateResourceMgr.h"
#include "SceneTemplateModel.h"
#include "SceneTemplateHelpers.h"
#include <PLSLoadingAnimation.h>

class PLSTextLoadingView;

QT_BEGIN_NAMESPACE
namespace Ui {
class SceneTemplateToast;
class SceneTemplateMainScene;
}
QT_END_NAMESPACE

class SceneTemplateMainSceneItem;
class QLabel;

// Toast widget shown at top-right when a partial download fails.
class SceneTemplateToast : public QFrame {
	Q_OBJECT
public:
	explicit SceneTemplateToast(QWidget *parent = nullptr);
	~SceneTemplateToast() override;

	void customResize();
	void setRefreshing(bool refreshing);

signals:
	void refreshRequested();

private:
	Ui::SceneTemplateToast *ui;
	QIcon m_refreshIcon;
	std::unique_ptr<PLSLoadingAnimation> m_refreshLoadingHelper;
};

// Port of PLSSceneTemplateMainScene: the main list view showing all scene template cards.
class SceneTemplateMainScene : public QWidget {
	Q_OBJECT

public:
	explicit SceneTemplateMainScene(QWidget *parent = nullptr);
	~SceneTemplateMainScene() override;

	void showMainSceneView();
	void beginListSession();
	void endListSession();
	void refreshFirstPageResources();

signals:
	void detailRequested(const SceneTemplateItem &item);

public slots:
	void updateSceneList();
	void refreshItems(const QString &groupId);

protected:
	bool eventFilter(QObject *watcher, QEvent *event) override;

private:
	void initFlowLayout();
	void showLoading(QWidget *parent, const char *loadingText = "SceneTemplate.Label.Loading");
	void hideLoading();
	void showLoadMoreLoading();
	void hideLoadMoreLoading();
	void updateLoadMoreLoadingWidth();
	void startLoadMoreLoadingAnimation();
	void updateComboBoxList();
	void showRetry();
	void hideRetry();
	void showToast();
	void showResourceFailureToast();
	int getMarginTopAndBottom();
	void activateFlowLayout();
	void loadMoreItems();
	struct RefreshBatchState;
	struct ActiveDemandDownload;
	void onItemCheckCompleted(const QString &groupId, const std::shared_ptr<RefreshBatchState> &state, const pls::rsm::Item &item, bool ok, qint64 downloadDurationMs,
				  qint64 checkDurationMs, int orderIndex);
	void createPendingItemsBatch(const QString &groupId, const std::shared_ptr<RefreshBatchState> &state);
	void enqueueDetailThumbnailPrefetch(const QString &itemId);
	void startDetailThumbnailPrefetches();

	// State threaded through refreshItemsBatch() and retained between scroll events so the
	// selected group's items are rendered in bounded batches across event-loop turns.
	struct RefreshBatchState {
		enum class InitialThumbnailToastState {
			NotNeeded,
			CheckingCache,
			FailurePending,
			SuppressToast,
			ShowOnFailure,
		};

		QString groupId;
		std::list<pls::rsm::Item> items;
		std::list<pls::rsm::Item>::iterator it;
		int iIndex = 0;
		int displayLimit = 0;
		int generation = 0;
		int batchTargetCount = 0;
		int batchIssuedCount = 0;
		int activeDownloadCount = 0;
		bool loadMorePending = false;
		int initialThumbnailCacheChecksRemaining = 0;
		InitialThumbnailToastState initialThumbnailToastState = InitialThumbnailToastState::NotNeeded;
		struct CheckedItem {
			pls::rsm::Item item;
			bool ok = false;
			qint64 downloadDurationMs = 0;
			qint64 checkDurationMs = 0;
			int orderIndex = 0;
		};
		std::vector<CheckedItem> pendingItems;
	};
	struct ActiveDemandDownload {
		std::shared_ptr<RefreshBatchState> state;
		pls::rsm::Item item;
		pls::rsm::ResourceType resourceTypes = pls::rsm::ResourceType::Thumbnail;
		QElapsedTimer timer;
		int orderIndex = 0;
	};
	void refreshItemsBatch(const QString &groupId, const std::shared_ptr<RefreshBatchState> &state);
	void finishRefreshing();

private:
	Ui::SceneTemplateMainScene *ui;
	FlowLayout *m_FlowLayout = nullptr;
	QPointer<PLSTextLoadingView> m_pWidgetLoadingBG;
	QPointer<QObject> m_pWidgetLoadingBGParent;
	QPointer<QWidget> m_pWidgetLoadMoreLoading;
	QPointer<QLabel> m_pLoadMoreLoadingIcon;
	std::unique_ptr<PLSLoadingAnimation> m_loadMoreLoadingAnimation;
	QWidget *m_pWidgetRetryContainer = nullptr;
	SceneTemplateToast *m_toast = nullptr;

	bool m_bRefreshing = false;
	bool m_refreshPending = false;
	QString m_pendingGroupId;
	// Bumped every time updateSceneList() clears the layout for a new category/filter selection.
	// A RefreshBatchState created before the bump is stale once its generation no longer matches --
	// refreshItemsBatch() stops appending its (now superseded) items instead of mixing them with
	// whatever the new selection renders into the freshly-cleared layout.
	int m_refreshGeneration = 0;
	int m_visibleItemLimit = kSceneTemplateInitialVisibleItemCount;
	std::shared_ptr<RefreshBatchState> m_currentRefreshState;
	QMap<QString, ActiveDemandDownload> m_activeDemandDownloads;
	QStringList m_pendingDetailThumbnailPrefetches;
	QSet<QString> m_activeDetailThumbnailPrefetches;
	QSet<QString> m_readyMainThumbnails;
	QSet<QString> m_readyDetailThumbnails;
	QElapsedTimer m_sceneOpenTimer;
	bool m_firstBatchTimingPending = false;
	bool m_loadingCategoryMetadata = false;
	bool m_listSessionActive = false;
	bool m_resourceToastShown = false;
	bool m_refreshingVisibleItems = false;
	bool m_refreshHasFailure = false;

	// Debounces main-thumbnail resource completions and onJsonDownloaded (fires once per
	// category JSON refresh), both of which can trigger an updateComboBoxList()/
	// refreshItems() re-render for the same group. A burst of either right after a group's
	// first load would otherwise each independently queue their own re-render, cascading into
	// several redundant full re-renders; restarting this shared timer collapses the whole burst
	// into a single call shortly after it quiets down.
	QTimer m_refreshDebounceTimer;

	// Set by onJsonDownloaded (group list may have changed); consumed by the debounce timer's
	// timeout handler to decide between a full updateComboBoxList() rebuild and a lightweight
	// refreshItems() re-render that reuses existing cards in place (a thumbnail completion alone
	// never changes the group list, so it doesn't need the full rebuild's combobox reset/full-grid
	// teardown -- see refreshItemsBatch()'s dedup'd FlowLayout::addWidget() reuse path).
	bool m_pendingFullRefresh = false;

	QMap<QString, SceneTemplateMainSceneItem *> m_mapItems;
};
