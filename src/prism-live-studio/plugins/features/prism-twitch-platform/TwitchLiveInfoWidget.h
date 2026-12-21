/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PRISM_TWITCH_LIVE_INFO_WIDGET_H
#define PRISM_TWITCH_LIVE_INFO_WIDGET_H

#include "TwitchPlatform.h"
#include <PLSLiveInfo.h>

#include <memory>

#include <QHash>
#include <QList>
#include <QPixmap>
#include <QStringList>
#include <QWidget>

class PLSTextLoadingView;
class FlowLayout;
class PLSCategoryPopup;
class QCheckBox;
class QCloseEvent;
class QEvent;
class QFrame;
class QLabel;
class QPushButton;
class QResizeEvent;
class QShowEvent;
class QStandardItemModel;
class QTimer;

struct TwitchApiError;

namespace Ui {
class TwitchClassificationPopup;
class TwitchLiveInfoWidget;
}

class TwitchLiveInfoWidget : public PLSLiveInfo {
	Q_OBJECT

public:
	TwitchLiveInfoWidget(std::weak_ptr<TwitchPlatform> platform, const QString &channelId, QWidget *parent = nullptr);
	~TwitchLiveInfoWidget() override;

	QIcon channelIcon(bool isError) const override;
	void refreshLiveInfo() override;
	bool validateLiveInfo() override;
	bool hasLiveInfoChanges() const override;
	void saveLiveInfo(bool isPrepareLive) override;
	void cancelPendingLiveInfoRequests() override;

	bool isBusy() const { return m_busy; }

protected:
	void showEvent(QShowEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void closeEvent(QCloseEvent *event) override;
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	void initializeUi();
	void loadLiveInfo();
	void applyLiveInfo(const TwitchLiveInfoBundle &bundle);
	void setBusy(bool busy, const QString &message = {}, bool showLoadingView = true);
	void cancelRequests();
	void registerSession();
	void unregisterSession();

	bool enforceTitleLimit();
	QString validationError() const;
	TwitchLiveInfoState collectDraft() const;
	void saveDraft();

	void scheduleCategorySearch();
	void startCategorySearch();
	void showCategoryPopup();
	void hideCategoryPopup();
	void showCategoryResults(const QList<TwitchCategory> &categories, quint64 sequence);
	void selectCategory(const TwitchCategory &category, const QPixmap &cover = {});
	void clearCategory();
	void updateCategoryNameLabel(const QString &categoryName);
	void setCategoryDetailVisible(bool visible);
	void requestCategoryCover(const TwitchCategory &category, QLabel *target, quint64 sequence);

	void addTag(const QString &value);
	void addTagFromSearch();
	void removeTag(const QString &value);
	void updateTagCharacterCount();
	void refreshTagChips();

	void buildClassificationPopup();
	void toggleClassificationPopup();
	void updateClassificationSummary();
	void removeClassification(const QString &classificationId);
	void refreshClassificationChips();

	void reportFatalError(const TwitchApiError &apiError);
	void reportSaveError(const TwitchApiError &apiError);
	QString errorCode(const TwitchApiError &apiError, const QString &operation) const;
	static bool liveInfoEquals(const TwitchLiveInfoState &left, const TwitchLiveInfoState &right);

	std::unique_ptr<Ui::TwitchLiveInfoWidget> m_ui;
	std::unique_ptr<Ui::TwitchClassificationPopup> m_classificationPopupUi;
	std::weak_ptr<TwitchPlatform> m_platform;
	QString m_channelId;
	TwitchLiveInfoState m_draft;
	TwitchLiveInfoState m_savedDraft;
	QList<TwitchContentClassificationLabel> m_classificationCatalog;

	PLSCategoryPopup *m_categoryPopup = nullptr;
	QStandardItemModel *m_categoryModel = nullptr;
	QTimer *m_categoryTimer = nullptr;
	FlowLayout *m_tagFlowLayout = nullptr;
	QStringList m_tags;
	QFrame *m_contentClassificationPopup = nullptr;
	QHash<QString, QCheckBox *> m_classificationChecks;
	FlowLayout *m_classificationFlowLayout = nullptr;

	quint64 m_lifetimeGeneration = 0;
	quint64 m_categorySearchSequence = 0;
	quint64 m_categoryCoverSequence = 0;
	quint64 m_liveInfoSessionId = 0;
	bool m_initialized = false;
	bool m_loaded = false;
	bool m_hasSavedDraft = false;
	bool m_busy = false;
	bool m_categoryPopupDismissed = false;
	bool m_windowFilterInstalled = false;
	bool m_updatingTitle = false;
	bool m_titleEmpty = true;
	bool m_categorySearchFailed = false;
};

#endif // PRISM_TWITCH_LIVE_INFO_WIDGET_H
