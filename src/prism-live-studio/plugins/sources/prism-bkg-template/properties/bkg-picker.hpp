/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include "../bkg-catalog.hpp"
#include "../bkg-tab-rules.hpp"

#include <atomic>
#include <memory>

#include <QList>
#include <QHash>
#include <QPoint>
#include <QPair>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QWidget>

class QAbstractButton;
class QButtonGroup;
class QEvent;
class QGridLayout;
class QHBoxLayout;
class QResizeEvent;
class QPushButton;
class QShowEvent;
class QScrollArea;
class QStackedWidget;
class QToolButton;
class QVBoxLayout;
class QWidget;
class SPCheckBox;
class BackgroundTemplateCell;

// Blocks until every background import thread spawned by importFiles() (across all
// BackgroundTemplatePicker instances) has finished. Call from obs_module_unload() before
// the plugin DLL is unmapped, since those threads execute this DLL's own decode code.
void bkg_picker_join_import_threads();

class BackgroundTemplatePicker : public QWidget {
	Q_OBJECT
public:
	explicit BackgroundTemplatePicker(QWidget *parent = nullptr);

	void setSelectedItem(const QString &itemId, bool selectHomeTab = false);
	bool isSelectedItemHomeTab() const;
	QString selectedItemId() const { return m_selectedItemId; }

	void resetToDefaultTab();

	void setMotionOff(bool off);
	bool motionOff() const;

	void reloadAll();

	void refreshRecent();

	protected:
	bool event(QEvent *event) override;
	void showEvent(QShowEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	bool eventFilter(QObject *watched, QEvent *event) override;

signals:
	void itemSelected(const BackgroundTemplateItem &item);
	void motionOffToggled(bool off);

private:
	// One tab and the page it owns. The set is rebuilt from the category's groups
	// (rebuildTabs()), so nothing here assumes a fixed count or a fixed index per group.
	struct TabPage {
		bkg::tab_kind_t kind = bkg::tab_kind_t::Server;
		QString groupId; // empty for the RECENT tab, whose items are the used-item record
		bool built = false;

		QAbstractButton *tabButton = nullptr;
		QWidget *scroll = nullptr;
		QVBoxLayout *pageLayout = nullptr;
		QWidget *gridHost = nullptr;
		QGridLayout *grid = nullptr;
		QWidget *emptyHost = nullptr;           // RECENT / MY only
		QWidget *loadingHost = nullptr;         // server tabs only
		QWidget *retryHost = nullptr;           // server tabs only
		QPushButton *deleteAllButton = nullptr; // MY only
	};

	void buildUi();
	// Brings the tab row and the stacked pages in line with the category's current groups.
	// Re-entrant on purpose: the first build runs off the cached virtual_bg.json, and a group
	// the server added since only appears once the download completes (onResourcesReady).
	void rebuildTabs();
	QList<QPair<bkg::tab_kind_t, QString>> desiredTabs() const;
	TabPage createTabPage(bkg::tab_kind_t kind, const QString &groupId);
	void equalizeTabWidths();
	void updateTabScrollButtons();
	void scrollTabs(int direction);
	// Scrolls the tab row so the given tab's button is fully inside the viewport. Called whenever
	// a tab is switched programmatically (source change, restore, import) so the checked pill the
	// user just jumped to is actually visible instead of left scrolled out of the row.
	void ensureTabButtonVisible(int tab);
	int indexOfKind(bkg::tab_kind_t kind) const;
	int indexOfGroup(const QString &groupId) const;
	int homeTabIndex(const BackgroundTemplateItem &item) const;
	int firstServerTabIndex() const;
	void rebuildKind(bkg::tab_kind_t kind);
	void rebuildServerPages();
	void rebuildPage(int tab);
	void reserveLocalizedTextWidths();

	QWidget *makeEmptyState(bool withAddButton, const char *tipKey);
	QWidget *makeLoadingHost();
	QWidget *makeRetryHost();
	void onRetryDownload();
	void onResourcesReady(bool ok);
	void onItemDownloaded(const QString &itemId, bool ok);
	void setItemLoading(const QString &itemId, bool loading);
	void applyHighlight();
	void updateMotionOffEnabled(const BackgroundTemplateItem &selected);
	void onCellClicked(BackgroundTemplateCell *cell);
	void onDeleteRequested(const QString &itemId);
	void onDeleteAllRequested();
	void chooseLocalFiles();
	void importFiles(const QStringList &files);
	void repairMissingThumbnails(const QList<BackgroundTemplateItem> &items);
	void loadThumbnailAsync(const QString &itemId, const QString &thumbnailPath);
	void cancelPendingSelection();
	void finishItemDownload(const QString &itemId);

	QList<BackgroundTemplateItem> itemsForTab(int tab) const;

	QButtonGroup *m_tabGroup = nullptr;
	QScrollArea *m_tabScrollArea = nullptr;
	QWidget *m_tabScrollContent = nullptr;
	QHBoxLayout *m_tabLayout = nullptr;
	QToolButton *m_tabLeftArrow = nullptr;
	QToolButton *m_tabRightArrow = nullptr;
	QPoint m_tabDragStart;
	int m_tabDragScrollValue = 0;
	bool m_tabDragging = false;
	QStackedWidget *m_stack = nullptr;
	SPCheckBox *m_motionOff = nullptr;

	QList<TabPage> m_tabs;
	// One decode may serve cells for the same item in multiple built tabs.
	QHash<QString, QList<QPointer<BackgroundTemplateCell>>> m_pendingThumbnailCells;
	QSet<QString> m_thumbnailDownloadRequested;
	QHash<QString, QPointer<BackgroundTemplateCell>> m_loadingCells;

	QString m_selectedItemId;
	bool m_homeTabSelectionPending = false;
	bool m_homeTabSelectionResolved = false;
	bool m_selectedIsPrismMotion = false;
	// Set only by onRetryDownload(); lets onResourcesReady() tell a user-triggered retry that
	// is still empty apart from the silent Retry state shown on first open.
	bool m_userRetryPending = false;
	QSet<QString> m_pendingDownloadItemIds;
	QString m_pendingApplyItemId;
	// reserveLocalizedTextWidths() needs the fonts the dialog's stylesheet resolves, which are
	// only in effect once this widget is inside the dialog and about to be shown, so it runs from
	// showEvent() and this keeps it to the first show.
	bool m_textWidthsReserved = false;
	bool m_dpiRefreshPending = false;
	std::shared_ptr<std::atomic<quint64>> m_thumbnailLoadGeneration = std::make_shared<std::atomic<quint64>>(0);
	// itemIds whose missing thumbnail this picker already tried to regenerate, so a file that
	// fails to decode is not re-attempted on every MY page rebuild.
	QSet<QString> m_thumbnailRepairAttempted;
};
