/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSScheduleComboxMenu.h"

#include "InstanceManager.h"
#include "IOBSThemeAPI.h"
#include "ui_PLSScheduleComboxItem.h"

#include <QAbstractItemView>
#include <QCursor>
#include <QDateTime>
#include <QEvent>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPixmap>
#include <QPointer>
#include <QResizeEvent>
#include <QScrollBar>
#include <QTimer>
#include <QWidgetAction>

#include <PLSLoadingAnimation.h>
#include <libprism.h>

#include <algorithm>

namespace {
constexpr int MAX_VISIBLE_ITEMS = 5;
QMap<QString, QString> g_thumbnailCache;
}

PLSScheduleComboxMenu::PLSScheduleComboxMenu(QWidget *parent) : QMenu(parent)
{
	m_listWidget = new QListWidget(this);
	m_listWidget->setObjectName(QStringLiteral("scheduleListWidget"));
	m_listWidget->setViewMode(QListView::ListMode);
	m_listWidget->setFocusPolicy(Qt::NoFocus);
	m_listWidget->setSelectionMode(QAbstractItemView::NoSelection);
	m_listWidget->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

	auto *action = new QWidgetAction(this);
	action->setDefaultWidget(m_listWidget);
	addAction(action);

	installEventFilter(this);
	setWindowFlag(Qt::NoDropShadowWindowHint);
	connect(m_listWidget, &QListWidget::itemClicked, this, &PLSScheduleComboxMenu::itemDidSelect);
	setupTimer();
}

void PLSScheduleComboxMenu::setConfig(const PLSScheduleComboxConfig &config)
{
	m_config = config;
}

void PLSScheduleComboxMenu::setupDatas(const std::vector<PLSScheComboxItemData> &datas, int buttonWidth)
{
	m_leftTimer->stop();
	m_listWidget->clear();
	m_items.clear();

	int visibleCount = 0;
	int widgetHeight = 2;
	bool needsTimer = false;

	for (const auto &data : datas) {
		bool ignoreItem = false;
		const QString detail = getDetailTime(data, ignoreItem);
		if (ignoreItem)
			continue;

		needsTimer = needsTimer || data.needShowTimeLeftTimer;
		if (visibleCount < MAX_VISIBLE_ITEMS)
			widgetHeight += data.itemHeight;
		++visibleCount;
		addItem(detail, data, data.itemHeight);
	}

	if (visibleCount == 0) {
		const auto placeholder = std::find_if(datas.cbegin(), datas.cend(), [](const auto &data) { return data.type == PLSScheComboxItemType::Ty_Placeholder; });
		if (placeholder != datas.cend()) {
			widgetHeight += placeholder->itemHeight;
			addItem(placeholder->time, *placeholder, placeholder->itemHeight);
			++visibleCount;
		}
	}

	m_listWidget->setFixedSize(buttonWidth, widgetHeight);
	setFixedSize(buttonWidth, widgetHeight);
	const bool scrollable = visibleCount > MAX_VISIBLE_ITEMS;
	m_listWidget->setVerticalScrollBarPolicy(scrollable ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
	m_listWidget->verticalScrollBar()->setEnabled(scrollable);

	if (needsTimer)
		m_leftTimer->start();
}

void PLSScheduleComboxMenu::setHeightAfterShow(int buttonWidth)
{
	m_listWidget->setFixedWidth(buttonWidth);
	setFixedWidth(buttonWidth);
}

void PLSScheduleComboxMenu::addItem(const QString &detail, const PLSScheComboxItemData &data, int itemHeight)
{
	auto *item = new QListWidgetItem;
	item->setData(Qt::UserRole, QVariant::fromValue(data));
	item->setSizeHint(QSize(0, itemHeight));
	if (data.type == PLSScheComboxItemType::Ty_Header || data.type == PLSScheComboxItemType::Ty_Loading) {
		item->setFlags(item->flags() & ~(Qt::ItemIsSelectable | Qt::ItemIsEnabled));
	}

	m_listWidget->addItem(item);
	auto *widget = new PLSScheduleComboxItem(data, m_config, m_listWidget);
	widget->setDetailLabelStr(detail);
	m_listWidget->setItemWidget(item, widget);
	m_items.push_back(widget);
}

void PLSScheduleComboxMenu::updateDetailLabel()
{
	std::vector<QString> expiredIds;
	for (auto *menuItem : m_items) {
		if (!menuItem || !menuItem->getData().needShowTimeLeftTimer)
			continue;

		bool willDelete = false;
		const auto &data = menuItem->getData();
		menuItem->setDetailLabelStr(getDetailTime(data, willDelete));
		if (willDelete && !data._id.isEmpty())
			expiredIds.push_back(data._id);
	}

	if (!expiredIds.empty())
		emit scheduleItemExpired(expiredIds);
}

void PLSScheduleComboxMenu::setupTimer()
{
	m_leftTimer = new QTimer(this);
	m_leftTimer->setInterval(1000);
	connect(m_leftTimer, &QTimer::timeout, this, &PLSScheduleComboxMenu::updateDetailLabel);
}

void PLSScheduleComboxMenu::itemDidSelect(const QListWidgetItem *item)
{
	if (!item)
		return;

	const auto data = item->data(Qt::UserRole).value<PLSScheComboxItemData>();
	if (data.type == PLSScheComboxItemType::Ty_Header || data.type == PLSScheComboxItemType::Ty_Loading) {
		return;
	}

	emit scheduleItemClicked(data._id);
	emit scheduleItemDataClicked(data);
}

bool PLSScheduleComboxMenu::eventFilter(QObject *object, QEvent *event)
{
	if (object == this && event->type() == QEvent::KeyPress) {
		auto *keyEvent = static_cast<QKeyEvent *>(event);
		if (keyEvent->key() != Qt::Key_Enter && keyEvent->key() != Qt::Key_Return)
			return true;

		const QPoint localPoint = m_listWidget->viewport()->mapFromGlobal(QCursor::pos());
		if (auto *item = m_listWidget->itemAt(localPoint))
			itemDidSelect(item);
		else
			hide();
		return true;
	}

	if (object == this && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick)) {
		auto *mouseEvent = static_cast<QMouseEvent *>(event);
		if (parentWidget()) {
			const QRect parentRect(parentWidget()->mapToGlobal(QPoint(0, 0)), parentWidget()->size());
			if (parentRect.contains(mouseEvent->globalPosition().toPoint())) {
				hide();
				return true;
			}
		}
	}

	return QMenu::eventFilter(object, event);
}

void PLSScheduleComboxMenu::hideEvent(QHideEvent *event)
{
	m_leftTimer->stop();
	m_items.clear();
	m_listWidget->clear();
	QMenu::hideEvent(event);
}

void PLSScheduleComboxMenu::showEvent(QShowEvent *event)
{
	QMenu::showEvent(event);
}

QString PLSScheduleComboxMenu::getDetailTime(const PLSScheComboxItemData &data, bool &willDelete) const
{
	willDelete = false;
	if (!data.needShowTimeLeftTimer)
		return data.time;

	const qint64 referenceTime = data.isNewLive ? data.timeStamp : data.endTimeStamp;
	const qint64 now = m_config.nowProvider ? m_config.nowProvider() : QDateTime::currentSecsSinceEpoch();
	if (data.isNewLive) {
		const qint64 secondsLeft = referenceTime - now;
		if (secondsLeft > 0 && secondsLeft < 10 * 60)
			return m_config.leftTimeText + QStringLiteral(" ") + formatLeftTime(secondsLeft);
		return data.time;
	}

	const qint64 elapsed = now - referenceTime;
	const qint64 secondsLeft = qMax<qint64>(0, 10 * 60 - elapsed);
	willDelete = elapsed >= 10 * 60;
	return m_config.recentlyStreamedText.arg(formatLeftTime(secondsLeft));
}

QString PLSScheduleComboxMenu::formatLeftTime(qint64 seconds)
{
	return QStringLiteral("%1:%2").arg(seconds / 60, 2, 10, QLatin1Char('0')).arg(seconds % 60, 2, 10, QLatin1Char('0'));
}

PLSScheduleComboxItem::PLSScheduleComboxItem(const PLSScheComboxItemData &data, const PLSScheduleComboxConfig &config, QWidget *parent)
	: QWidget(parent), m_data(data), m_thumbnailLoader(config.thumbnailLoader)
{
	ui = new Ui::PLSScheduleComboxItem;
	ui->setupUi(this);
	ui->bgWidget->layout()->setContentsMargins(12, 0, 6, 0);
	ui->leftWidget->layout()->setContentsMargins(0, 0, 9, 0);

	if (data.type == PLSScheComboxItemType::Ty_Header)
		pls_flush_style_recursively(ui->bgWidget, "status", QStringLiteral("header"));

	auto iconPolicy = ui->iconLabel->sizePolicy();
	iconPolicy.setRetainSizeWhenHidden(false);
	ui->iconLabel->setSizePolicy(iconPolicy);
	ui->iconLabel->setVisible(data.showIcon);

	const bool hasImage = data.type == PLSScheComboxItemType::Ty_Loading || !data.imgUrl.isEmpty();
	ui->leftWidget->setVisible(hasImage);
	if (hasImage) {
		pls_flush_style(ui->imgLabel, "loading", data.type == PLSScheComboxItemType::Ty_Loading);
		ui->imgLabel->setScaledContents(true);
		if (data.type == PLSScheComboxItemType::Ty_Loading) {
			const auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
			const auto style = theme && theme->isLight() ? PLSLoadingAnimation::Style::Black : PLSLoadingAnimation::Style::White;
			m_loadingAnimation = std::make_unique<PLSLoadingAnimation>(style, [this](const QPixmap &pixmap) { ui->imgLabel->setPixmap(pixmap); });
			m_loadingAnimation->start();
		} else {
			downloadThumbnail(data.imgUrl);
		}
	}

	ui->rightImageLabel->setVisible(data.isShowRightIcon);
	ui->titleLabel->setText(elidedTitle());
	ui->detailLabel->setText(data.time);
	ui->detailLabel->setVisible(data.type != PLSScheComboxItemType::Ty_NormalLive && !data.time.isEmpty());
	ui->titleLabel->setAlignment(ui->detailLabel->isVisible() ? Qt::AlignBottom | Qt::AlignLeft : Qt::AlignVCenter | Qt::AlignLeft);
	ui->detailLabel->setAlignment(Qt::AlignTop | Qt::AlignLeft);

	pls_flush_style(ui->titleLabel, "selected", data.isSelect);
	pls_flush_style(ui->detailLabel, "selected", data.isSelect);
	pls_flush_style(ui->bgWidget, "selected", data.isSelect);
	pls_flush_style(ui->detailLabel, "expired", data.isExpired);
}

PLSScheduleComboxItem::~PLSScheduleComboxItem()
{
	delete ui;
}

void PLSScheduleComboxItem::downloadThumbnail(const QString &url)
{
	if (const auto cachedPath = g_thumbnailCache.value(url); !cachedPath.isEmpty()) {
		ui->imgLabel->setPixmap(QPixmap(cachedPath));
		return;
	}

	if (!m_thumbnailLoader)
		return;

	QPointer<PLSScheduleComboxItem> guard(this);
	m_thumbnailLoader(this, url, [guard, url](bool ok, const QString &imagePath) {
		if (!guard || !ok)
			return;
		g_thumbnailCache.insert(url, imagePath);
		guard->ui->imgLabel->setPixmap(QPixmap(imagePath));
	});
}

void PLSScheduleComboxItem::setDetailLabelStr(const QString &text)
{
	if (ui->detailLabel->isVisible())
		ui->detailLabel->setText(text);
}

void PLSScheduleComboxItem::resizeEvent(QResizeEvent *event)
{
	ui->titleLabel->setText(elidedTitle());
	QWidget::resizeEvent(event);
}

QString PLSScheduleComboxItem::elidedTitle() const
{
	return QFontMetrics(ui->titleLabel->font()).elidedText(m_data.title, Qt::ElideRight, qMax(20, ui->rightWidget->width() - 10));
}
