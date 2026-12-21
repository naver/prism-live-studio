/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QMenu>
#include <QMetaType>

#include <functional>
#include <memory>
#include <vector>

#include "libprism-globals.h"

class QLabel;
class QListWidget;
class QListWidgetItem;
class QTimer;
class PLSLoadingAnimation;

inline constexpr int SCHEDULE_ITEM_HEIGHT_30 = 30;
inline constexpr int SCHEDULE_ITEM_HEIGHT_40 = 40;
inline constexpr int SCHEDULE_ITEM_HEIGHT_53 = 53;
inline constexpr int SCHEDULE_ITEM_HEIGHT_70 = 70;

namespace pls::schedule {
Q_NAMESPACE
enum class PLSScheComboxItemType { Ty_NormalLive, Ty_Loading, Ty_Header, Ty_Placeholder, Ty_Schedule };
Q_ENUM_NS(PLSScheComboxItemType)
}

using PLSScheComboxItemType = pls::schedule::PLSScheComboxItemType;

struct PLSScheComboxItemData {
	QString _id;
	QString title;
	qint64 timeStamp = 0;
	PLSScheComboxItemType type = PLSScheComboxItemType::Ty_NormalLive;
	QString time;
	QString imgUrl;
	bool showIcon = false;
	bool needShowTimeLeftTimer = false;
	bool isNewLive = true;
	qint64 endTimeStamp = 0;
	int itemHeight = SCHEDULE_ITEM_HEIGHT_70;
	bool isShowRightIcon = false;
	bool isSelect = false;
	QString platformName;
	bool isExpired = false;
};

Q_DECLARE_METATYPE(PLSScheComboxItemData)

using PLSScheduleThumbnailCallback = std::function<void(bool ok, const QString &imagePath)>;
using PLSScheduleThumbnailLoader = std::function<void(QObject *receiver, const QString &url, const PLSScheduleThumbnailCallback &callback)>;
using PLSScheduleNowProvider = std::function<qint64()>;

struct LIBPRISM_API PLSScheduleComboxConfig {
	QString leftTimeText;
	QString recentlyStreamedText;
	PLSScheduleThumbnailLoader thumbnailLoader;
	PLSScheduleNowProvider nowProvider;
};

class PLSScheduleComboxItem;

class LIBPRISM_API PLSScheduleComboxMenu : public QMenu {
	Q_OBJECT

public:
	explicit PLSScheduleComboxMenu(QWidget *parent = nullptr);

	void setConfig(const PLSScheduleComboxConfig &config);
	void setupDatas(const std::vector<PLSScheComboxItemData> &datas, int buttonWidth);
	QString getDetailTime(const PLSScheComboxItemData &data, bool &willDelete) const;
	void setHeightAfterShow(int buttonWidth);

signals:
	void scheduleItemClicked(const QString &data);
	void scheduleItemDataClicked(const PLSScheComboxItemData &data);
	void scheduleItemExpired(std::vector<QString> ids);

protected:
	bool eventFilter(QObject *object, QEvent *event) override;
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;

private slots:
	void updateDetailLabel();

private:
	void addItem(const QString &detail, const PLSScheComboxItemData &data, int itemHeight);
	void setupTimer();
	void itemDidSelect(const QListWidgetItem *item);
	static QString formatLeftTime(qint64 seconds);

	QListWidget *m_listWidget = nullptr;
	QTimer *m_leftTimer = nullptr;
	PLSScheduleComboxConfig m_config;
	std::vector<PLSScheduleComboxItem *> m_items;
};

namespace Ui {
class PLSScheduleComboxItem;
}

class LIBPRISM_API PLSScheduleComboxItem : public QWidget {
	Q_OBJECT

public:
	explicit PLSScheduleComboxItem(const PLSScheComboxItemData &data, const PLSScheduleComboxConfig &config, QWidget *parent = nullptr);
	~PLSScheduleComboxItem() override;

	void setDetailLabelStr(const QString &text);
	const PLSScheComboxItemData &getData() const { return m_data; }

protected:
	void resizeEvent(QResizeEvent *event) override;

private:
	QString elidedTitle() const;
	void downloadThumbnail(const QString &url);

	Ui::PLSScheduleComboxItem *ui = nullptr;
	PLSScheComboxItemData m_data;
	PLSScheduleThumbnailLoader m_thumbnailLoader;
	std::unique_ptr<PLSLoadingAnimation> m_loadingAnimation;
};
