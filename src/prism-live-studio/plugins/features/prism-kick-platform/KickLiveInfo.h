/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once
#include <PLSLiveInfo.h>
#include <QList>
#include <QPointer>
#include <QPixmap>
#include <QTimer>
#include <memory>
#include <QString>
namespace Ui {
class KickLiveInfo;
}
class KickPlatform;
class QModelIndex;
class QStandardItemModel;
class PLSCategoryPopup;
struct KickCategory;
class KickLiveInfo final : public PLSLiveInfo {
	Q_OBJECT
public:
	KickLiveInfo(std::weak_ptr<KickPlatform> platform, const QString &channelId, QWidget *parent = nullptr);
	~KickLiveInfo() override;
	QIcon channelIcon(bool isError) const override;
	void refreshLiveInfo() override;
	bool validateLiveInfo() override;
	bool hasLiveInfoChanges() const override;
	void saveLiveInfo(bool isPrepareLive) override;
	void cancelPendingLiveInfoRequests() override;

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;
	void hideEvent(QHideEvent *event) override;

private:
	std::unique_ptr<Ui::KickLiveInfo> m_ui;
	QPointer<PLSCategoryPopup> m_categoryPopup;
	QStandardItemModel *m_categoryModel = nullptr;
	QTimer m_categorySearchTimer;
	std::weak_ptr<KickPlatform> m_platform;
	QString m_channelId;
	QString m_savedTitle;
	QString m_savedCategoryId;
	QString m_savedCategoryName;
	QString m_categoryId;
	QString m_categoryName;
	QString m_categoryThumbnailUrl;
	QPixmap m_categoryCover;
	quint64 m_generation = 0;
	quint64 m_categorySearchGeneration = 0;
	quint64 m_categoryCoverGeneration = 0;
	bool m_cacheInitialized = false;
	bool m_categoryPopupDismissed = false;
	bool m_updatingCategoryText = false;

	void setupCategorySearch();
	void ensureCategoryPopup();
	void updateCategoryDetail(const QPixmap &cover = {});
	void clearCategory();
	void loadSelectedCategoryCover(const QString &url);
	void requestCategorySearch();
	void searchCategories(const QString &query);
	void displayCategoryResults(const QList<KickCategory> &categories, const QString &keyword, const QString &emptyMessage);
	void loadCategoryCover(int row, const QString &url);
	void showCategoryPopup();
	void hideCategoryPopup(bool clear = true);
	void selectCategoryItem(const QModelIndex &index);
};
