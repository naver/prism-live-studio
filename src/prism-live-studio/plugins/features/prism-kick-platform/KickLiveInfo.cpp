/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "KickLiveInfo.h"
#include "KickPlatform.h"
#include "KickChannel.h"
#include "KickLocalizedText.h"
#include "ui_KickLiveInfo.h"
#include <PLSCategoryPopup.h>
#include <PLSCategoryDetail.h>
#include "PLSAPICommon.h"

#include <QLineEdit>
#include <QApplication>
#include <QFileInfo>
#include <QFocusEvent>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QPersistentModelIndex>
#include <QStandardItemModel>
#include <QListView>
#include <QScopedValueRollback>
#include <QToolButton>
#include <algorithm>
#include <QPointer>
#include <QValidator>
#include <PluginCSS.h>
#include <obs-module.h>

namespace {
using kick::moduleText;
using kick::tokenExpiredOrMessage;

class KickTitleLengthValidator final : public QValidator {
public:
	using QValidator::QValidator;

	State validate(QString &input, int &position) const override
	{
		if (KickChannel::titleLength(input) > KickChannel::kTitleMaxLength) {
			if (position < input.size())
				return Invalid;
			input = KickChannel::truncateTitle(input);
			position = input.size();
		}
		return Acceptable;
	}
};
}

KickLiveInfo::KickLiveInfo(std::weak_ptr<KickPlatform> platform, const QString &id, QWidget *parent)
	: PLSLiveInfo(parent), m_ui(std::make_unique<Ui::KickLiveInfo>()), m_platform(std::move(platform)), m_channelId(id)
{
	m_ui->setupUi(this);
	pls_use_css(this, {QStringLiteral("KickLiveInfo")}, {QStringLiteral("PLSLiveInfo"), QStringLiteral("PLSSearchLineEdit")});
	setRequiredLabelText(m_ui->titleLabel, moduleText("Kick.LiveInfo.TitleLabel", "Title"));
	setRequiredLabelText(m_ui->categoryLabel, moduleText("Kick.LiveInfo.CategoryLabel", "Category"));
	if (auto *guide = createOutputSettingGuideButton(this, moduleText("Kick.LiveInfo.OutputGuide", "Output setting guide")))
		m_ui->headerLayout->addWidget(guide, 0, Qt::AlignRight | Qt::AlignTop);
	m_ui->titleEdit->setPlaceholderText(moduleText("Kick.LiveInfo.TitlePlaceholder", "Enter a live title (up to 140 characters)"));
	m_ui->lineEditCategory->setPlaceholderText(moduleText("Kick.LiveInfo.CategoryPlaceholder", "Search game and category"));
	// Leave room for surrogate pairs; the validator enforces the API's code point limit.
	m_ui->titleEdit->setMaxLength(KickChannel::kTitleMaxLength * 2 + 1);
	m_ui->titleEdit->setValidator(new KickTitleLengthValidator(m_ui->titleEdit));

	setupCategorySearch();
}

KickLiveInfo::~KickLiveInfo()
{
	delete m_categoryPopup.data();
}

QIcon KickLiveInfo::channelIcon(bool isError) const
{
	const auto platform = m_platform.lock();
	return platform ? platform->channelIcon(isError) : QIcon{};
}

void KickLiveInfo::refreshLiveInfo()
{
	++m_generation;
	++m_categorySearchGeneration;
	hideLoading();
	hideCategoryPopup();
	m_ui->lineEditCategory->setToolTip(QString{});
	const auto platform = m_platform.lock();
	const auto channel = platform ? std::dynamic_pointer_cast<KickChannel>(platform->getChannelById(m_channelId)) : nullptr;
	if (!channel) {
		emit liveInfoOperationFinished(false, moduleText("Kick.LiveInfo.AccountUnavailable", "KICK account is unavailable."));
		return;
	}

	if (!m_cacheInitialized) {
		m_savedTitle = KickChannel::truncateTitle(channel->getTitle());
		m_savedCategoryId = channel->categoryId();
		m_savedCategoryName = channel->categoryName();
		m_categoryId = m_savedCategoryId;
		m_categoryName = m_savedCategoryName;
		m_categoryThumbnailUrl = channel->categoryThumbnailUrl();
		m_ui->titleEdit->setText(m_savedTitle);
		updateCategoryDetail();
		m_cacheInitialized = true;
	}

	const quint64 generation = m_generation;
	const QString initialTitle = m_ui->titleEdit->text();
	const QString initialCategoryText = m_ui->lineEditCategory->text();
	const QString initialCategoryId = m_categoryId;
	const QString initialCategoryName = m_categoryName;
	const bool titleWasUnmodified = initialTitle == m_savedTitle;
	const bool categoryWasUnmodified = initialCategoryText.isEmpty() && initialCategoryId == m_savedCategoryId && initialCategoryName == m_savedCategoryName;
	const std::weak_ptr<KickPlatform> weakPlatform = platform;
	const QPointer<KickLiveInfo> self(this);
	showLoading();
	platform->refreshLiveInfo(m_channelId, [self, weakPlatform, generation, initialTitle, initialCategoryText, initialCategoryId, initialCategoryName, titleWasUnmodified,
						categoryWasUnmodified](KickLiveInfoResult result) {
		if (!self || generation != self->m_generation)
			return;
		const auto platform = weakPlatform.lock();
		const auto channel = platform ? std::dynamic_pointer_cast<KickChannel>(platform->getChannelById(self->m_channelId)) : nullptr;
		self->hideLoading();
		if (!channel) {
			emit self->liveInfoOperationFinished(false, moduleText("Kick.LiveInfo.AccountUnavailable", "KICK account is unavailable."));
			return;
		}

		if (titleWasUnmodified && self->m_ui->titleEdit->text() == initialTitle) {
			self->m_savedTitle = KickChannel::truncateTitle(channel->getTitle());
			self->m_ui->titleEdit->setText(self->m_savedTitle);
		}
		const bool categoryUnchanged = categoryWasUnmodified && self->m_ui->lineEditCategory->text() == initialCategoryText && self->m_categoryId == initialCategoryId &&
					       self->m_categoryName == initialCategoryName;
		if (categoryUnchanged) {
			self->m_savedCategoryId = channel->categoryId();
			self->m_savedCategoryName = channel->categoryName();
			const bool sameCategory = self->m_categoryId == self->m_savedCategoryId;
			const QPixmap cover = sameCategory ? self->m_categoryCover : QPixmap{};
			if (!sameCategory || !channel->categoryThumbnailUrl().isEmpty())
				self->m_categoryThumbnailUrl = channel->categoryThumbnailUrl();
			self->m_categoryId = self->m_savedCategoryId;
			self->m_categoryName = self->m_savedCategoryName;
			self->updateCategoryDetail(cover);
		}
		QString errorMessage = result.errorMessage;
		if (!result.success && errorMessage.isEmpty())
			errorMessage = tokenExpiredOrMessage(result.tokenExpired, "Kick.LiveInfo.UpdateFailed", "Failed to update KICK live information.");
		emit self->liveInfoOperationFinished(result.success, errorMessage, result.tokenExpired, !result.success);
	});
}

bool KickLiveInfo::validateLiveInfo()
{
	return m_ui->titleEdit && !m_ui->titleEdit->text().trimmed().isEmpty() && KickChannel::titleLength(m_ui->titleEdit->text()) <= KickChannel::kTitleMaxLength && m_ui->lineEditCategory &&
	       KickChannel::isUsableCategory(m_categoryId, m_categoryName);
}

bool KickLiveInfo::hasLiveInfoChanges() const
{
	return m_ui->titleEdit && m_ui->lineEditCategory && (m_ui->titleEdit->text() != m_savedTitle || m_categoryId != m_savedCategoryId || m_categoryName != m_savedCategoryName);
}

void KickLiveInfo::saveLiveInfo(bool)
{
	if (!m_ui->titleEdit || m_ui->titleEdit->text().trimmed().isEmpty()) {
		emit liveInfoOperationFinished(false, moduleText("Kick.LiveInfo.TitleRequired", "Please enter a title."));
		return;
	}
	if (KickChannel::titleLength(m_ui->titleEdit->text()) > KickChannel::kTitleMaxLength) {
		emit liveInfoOperationFinished(false, moduleText("Kick.LiveInfo.TitleTooLong", "Title can contain up to 140 characters."));
		return;
	}
	if (!m_ui->lineEditCategory || !KickChannel::isUsableCategory(m_categoryId, m_categoryName)) {
		emit liveInfoOperationFinished(false, moduleText("Kick.LiveInfo.CategoryRequired", "Select a game or category from the search results."));
		return;
	}
	const auto platform = m_platform.lock();
	if (!platform) {
		emit liveInfoOperationFinished(false, moduleText("Kick.LiveInfo.AccountUnavailable", "KICK account is unavailable."));
		return;
	}
	if (!hasLiveInfoChanges()) {
		emit liveInfoOperationFinished(true, {});
		return;
	}

	const quint64 generation = ++m_generation;
	hideLoading();
	const QString title = m_ui->titleEdit->text();
	const QString categoryId = m_categoryId;
	const QString categoryName = m_categoryName;
	const QPointer<KickLiveInfo> self(this);
	platform->updateLiveInfo(m_channelId, title, categoryId, categoryName, m_categoryThumbnailUrl, [self, generation, title, categoryId, categoryName](KickLiveInfoResult result) {
		if (!self || generation != self->m_generation)
			return;
		if (result.success) {
			self->m_savedTitle = title;
			self->m_savedCategoryId = categoryId;
			self->m_savedCategoryName = categoryName;
		}
		if (result.errorMessage.isEmpty() && !result.success)
			result.errorMessage = tokenExpiredOrMessage(result.tokenExpired, "Kick.LiveInfo.UpdateFailed", "Failed to update KICK live information.");
		emit self->liveInfoOperationFinished(result.success, result.errorMessage, result.tokenExpired, !result.success);
	});
}

void KickLiveInfo::cancelPendingLiveInfoRequests()
{
	++m_generation;
	++m_categorySearchGeneration;
	++m_categoryCoverGeneration;
	hideCategoryPopup();
	hideLoading();
}

void KickLiveInfo::setupCategorySearch()
{
	m_categoryModel = new QStandardItemModel(this);
	m_ui->categoryDetail->hide();
	m_ui->categoryDetail->installEventFilter(this);
	m_ui->categoryDetail->removeButton()->setToolTip(moduleText("Kick.LiveInfo.CategoryLabel", "Category"));
	connect(m_ui->categoryDetail->removeButton(), &QToolButton::clicked, this, &KickLiveInfo::clearCategory);
	auto *search = m_ui->lineEditCategory;
	search->setMaxLength(100);
	search->installEventFilter(this);
	m_categorySearchTimer.setSingleShot(true);
	m_categorySearchTimer.setInterval(300);
	connect(&m_categorySearchTimer, &QTimer::timeout, this, &KickLiveInfo::requestCategorySearch);
	connect(search, &PLSSearchLineEdit::searchTriggered, this, [this]() { requestCategorySearch(); });
	connect(search, &QLineEdit::textChanged, this, [this](const QString &text) {
		if (m_updatingCategoryText)
			return;
		++m_categorySearchGeneration;
		m_categoryPopupDismissed = false;
		if (m_categoryPopup)
			m_categoryModel->clear();
		if (text.trimmed().isEmpty()) {
			hideCategoryPopup();
		} else if (m_ui->lineEditCategory->hasFocus()) {
			hideCategoryPopup(false);
			m_categorySearchTimer.start();
		}
	});
}

void KickLiveInfo::ensureCategoryPopup()
{
	if (m_categoryPopup)
		return;
	m_categoryPopup = new PLSCategoryPopup(this, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
	m_categoryPopup->setAttribute(Qt::WA_StyledBackground, true);
	m_categoryPopup->setAttribute(Qt::WA_ShowWithoutActivating, true);
	m_categoryPopup->setWindowFlag(Qt::WindowDoesNotAcceptFocus, true);
	m_categoryPopup->setFocusPolicy(Qt::NoFocus);
	m_categoryPopup->hide();
	m_categoryPopup->resultsView()->setModel(m_categoryModel);
	m_categoryPopup->setFocusProxy(m_ui->lineEditCategory);
	m_categoryPopup->resultsView()->setFocusProxy(m_ui->lineEditCategory);
	connect(m_categoryPopup->resultsView(), &QListView::clicked, this, &KickLiveInfo::selectCategoryItem);
	m_categoryPopup->installEventFilter(this);
	window()->installEventFilter(this);
}

void KickLiveInfo::updateCategoryDetail(const QPixmap &cover)
{
	hideCategoryPopup();
	++m_categoryCoverGeneration;
	m_categoryCover = cover;
	const QScopedValueRollback<bool> updating(m_updatingCategoryText, true);
	m_ui->lineEditCategory->clear();
	const bool selected = KickChannel::isUsableCategory(m_categoryId, m_categoryName);
	m_ui->categoryDetail->setCategoryName(m_categoryName);
	auto *label = m_ui->categoryDetail->coverLabel();
	label->setPixmap({});
	label->setText(m_categoryName.left(1).toUpper());
	if (!cover.isNull()) {
		label->setText({});
		label->setPixmap(PLSCategoryDetail::circularPixmap(cover, QSize(PLSCategoryDetail::CoverSize, PLSCategoryDetail::CoverSize)));
	}
	m_ui->categoryLabel->setFixedHeight(selected ? PLSCategoryDetail::DetailHeight : 40);
	m_ui->lineEditCategory->setVisible(!selected);
	m_ui->categoryDetail->setVisible(selected);
	if (selected)
		loadSelectedCategoryCover(m_categoryThumbnailUrl);
}

void KickLiveInfo::clearCategory()
{
	m_categoryId.clear();
	m_categoryName.clear();
	m_categoryThumbnailUrl.clear();
	updateCategoryDetail();
	m_ui->lineEditCategory->setFocus();
}

void KickLiveInfo::loadSelectedCategoryCover(const QString &url)
{
	if (url.isEmpty())
		return;
	const quint64 generation = m_categoryCoverGeneration;
	const QString categoryId = m_categoryId;
	const QPointer<KickLiveInfo> self(this);
	auto apply = [self, generation, categoryId](bool ok, const QString &path) {
		if (!self || generation != self->m_categoryCoverGeneration || categoryId != self->m_categoryId || !ok)
			return;
		const QPixmap cover(path);
		if (cover.isNull())
			return;
		self->m_categoryCover = cover;
		auto *label = self->m_ui->categoryDetail->coverLabel();
		label->setText({});
		label->setPixmap(PLSCategoryDetail::circularPixmap(cover, QSize(PLSCategoryDetail::CoverSize, PLSCategoryDetail::CoverSize)));
	};
	const QString cached = PLSAPICommon::getMd5ImagePath(url);
	if (!cached.isEmpty() && QFileInfo::exists(cached))
		apply(true, cached);
	else
		PLSAPICommon::downloadImageAsync(this, url, apply, false, cached);
}

void KickLiveInfo::requestCategorySearch()
{
	m_categorySearchTimer.stop();
	const auto *search = m_ui->lineEditCategory;
	if (!search->isEnabled() || !search->hasFocus() || search->text().trimmed().isEmpty())
		return;
	m_categoryPopupDismissed = false;
	searchCategories(search->text());
}

void KickLiveInfo::displayCategoryResults(const QList<KickCategory> &categories, const QString &keyword, const QString &emptyMessage)
{
	const auto *search = m_ui->lineEditCategory;
	if (keyword != search->text() || keyword.trimmed().isEmpty() || m_categoryPopupDismissed || !search->hasFocus() || !search->isVisible())
		return;
	ensureCategoryPopup();
	m_categoryModel->clear();
	if (categories.isEmpty()) {
		auto *item = new QStandardItem(emptyMessage);
		item->setData(true, PLSCategoryPopup::CategoryEmptyRole);
		item->setFlags(Qt::NoItemFlags);
		m_categoryModel->appendRow(item);
	} else {
		for (const auto &category : categories) {
			auto *item = new QStandardItem(category.name);
			item->setData(category.id, PLSCategoryPopup::CategoryIdRole);
			item->setData(category.name, PLSCategoryPopup::CategoryNameRole);
			item->setData(category.thumbnailUrl, PLSCategoryPopup::CategoryBoxArtUrlRole);
			item->setToolTip(category.name);
			item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
			m_categoryModel->appendRow(item);
			loadCategoryCover(m_categoryModel->rowCount() - 1, category.thumbnailUrl);
		}
	}
	if (!categories.isEmpty())
		m_categoryPopup->resultsView()->setCurrentIndex(m_categoryModel->index(0, 0));
	showCategoryPopup();
}

void KickLiveInfo::loadCategoryCover(int row, const QString &url)
{
	if (url.isEmpty())
		return;
	const QPersistentModelIndex index(m_categoryModel->index(row, 0));
	const QPointer<KickLiveInfo> self(this);
	auto apply = [self, index](bool ok, const QString &path) {
		if (!self || !self->m_categoryPopup || !index.isValid() || !ok)
			return;
		const QPixmap image(path);
		if (!image.isNull()) {
			if (auto *item = self->m_categoryModel->item(index.row()))
				item->setData(image, Qt::DecorationRole);
		}
	};
	const QString cached = PLSAPICommon::getMd5ImagePath(url);
	if (!cached.isEmpty() && QFileInfo::exists(cached))
		apply(true, cached);
	else
		PLSAPICommon::downloadImageAsync(this, url, apply, false, cached);
}

void KickLiveInfo::showCategoryPopup()
{
	if (!m_categoryPopup || m_categoryPopupDismissed)
		return;
	const int rows = std::min(5, m_categoryModel->rowCount());
	if (!rows)
		return;
	m_categoryPopup->resultsView()->setFixedHeight(PLSCategoryPopup::resultsHeight(rows));
	m_categoryPopup->showFor(m_ui->lineEditCategory);
}

void KickLiveInfo::hideCategoryPopup(bool clear)
{
	if (clear) {
		m_categorySearchTimer.stop();
		m_categoryPopupDismissed = true;
		++m_categorySearchGeneration;
		if (m_categoryPopup)
			m_categoryModel->clear();
	}
	if (m_categoryPopup)
		m_categoryPopup->hide();
}

void KickLiveInfo::selectCategoryItem(const QModelIndex &index)
{
	if (!index.isValid() || !index.flags().testFlag(Qt::ItemIsSelectable) || index.data(PLSCategoryPopup::CategoryEmptyRole).toBool())
		return;
	const auto id = index.data(PLSCategoryPopup::CategoryIdRole).toString();
	const auto name = index.data(PLSCategoryPopup::CategoryNameRole).toString();
	const auto url = index.data(PLSCategoryPopup::CategoryBoxArtUrlRole).toString();
	const auto cover = qvariant_cast<QPixmap>(index.data(Qt::DecorationRole));
	if (id.isEmpty())
		return;
	m_categoryId = id;
	m_categoryName = name;
	m_categoryThumbnailUrl = url;
	updateCategoryDetail(cover);
}

void KickLiveInfo::hideEvent(QHideEvent *event)
{
	hideCategoryPopup();
	PLSLiveInfo::hideEvent(event);
}

bool KickLiveInfo::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == m_ui->categoryDetail && event->type() == QEvent::Resize) {
		QTimer::singleShot(0, this, [this]() { m_ui->categoryDetail->setCategoryName(m_categoryName); });
	}
	if (watched == m_categoryPopup && event->type() == QEvent::Hide) {
		m_categoryPopupDismissed = true;
		m_categorySearchTimer.stop();
		++m_categorySearchGeneration;
	}
	if (watched == m_categoryPopup && (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease || event->type() == QEvent::ShortcutOverride)) {
		QApplication::sendEvent(m_ui->lineEditCategory, event);
		return true;
	}
	if (watched == m_ui->lineEditCategory) {
		if (event->type() == QEvent::FocusIn) {
			if (static_cast<QFocusEvent *>(event)->reason() != Qt::PopupFocusReason) {
				m_categoryPopupDismissed = false;
				if ((!m_categoryPopup || !m_categoryPopup->isVisible()) && !m_ui->lineEditCategory->text().trimmed().isEmpty())
					m_categorySearchTimer.start();
			}
		} else if (event->type() == QEvent::FocusOut) {
			if (static_cast<QFocusEvent *>(event)->reason() != Qt::PopupFocusReason)
				hideCategoryPopup();
		} else if (event->type() == QEvent::Hide || (event->type() == QEvent::EnabledChange && !m_ui->lineEditCategory->isEnabled())) {
			hideCategoryPopup();
		} else if (event->type() == QEvent::KeyPress && m_categoryPopup && m_categoryPopup->isVisible()) {
			auto *key = static_cast<QKeyEvent *>(event);
			auto *results = m_categoryPopup->resultsView();
			if (key->key() == Qt::Key_Escape) {
				hideCategoryPopup();
				return true;
			}
			if ((key->key() == Qt::Key_Down || key->key() == Qt::Key_Up) && m_categoryModel->rowCount()) {
				const int next = results->currentIndex().row() + (key->key() == Qt::Key_Down ? 1 : -1);
				results->setCurrentIndex(m_categoryModel->index(std::clamp(next, 0, m_categoryModel->rowCount() - 1), 0));
				results->scrollTo(results->currentIndex());
				return true;
			}
			if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && results->currentIndex().isValid()) {
				if (!key->isAutoRepeat())
					selectCategoryItem(results->currentIndex());
				return true;
			}
		}
	} else if (watched == window() && (event->type() == QEvent::WindowDeactivate || event->type() == QEvent::Hide || event->type() == QEvent::Move || event->type() == QEvent::Resize)) {
		hideCategoryPopup();
	}
	return PLSLiveInfo::eventFilter(watched, event);
}

void KickLiveInfo::searchCategories(const QString &query)
{
	if (query.trimmed().isEmpty())
		return;
	displayCategoryResults({}, query, moduleText("Kick.LiveInfo.Loading", "Loading live information..."));
	const quint64 generation = ++m_categorySearchGeneration;
	const QPointer<KickLiveInfo> self(this);
	if (const auto platform = m_platform.lock()) {
		platform->searchCategories(query, [self, generation, query](QList<KickCategory> categories, KickLiveInfoResult result) {
			if (!self || generation != self->m_categorySearchGeneration || self->m_ui->lineEditCategory->text() != query)
				return;

			QString emptyMessage;
			if (result.success)
				emptyMessage = moduleText("Kick.LiveInfo.CategoryNoResults", "No search results.");
			else if (!result.errorMessage.isEmpty())
				emptyMessage = result.errorMessage;
			else
				emptyMessage = tokenExpiredOrMessage(result.tokenExpired, "Kick.LiveInfo.CategoryNetworkError", "A network error occurred.");
			self->displayCategoryResults(categories, query, emptyMessage);
			if (!result.success && result.tokenExpired)
				emit self->liveInfoTokenExpired();
		});
	} else {
		displayCategoryResults({}, query, moduleText("Kick.LiveInfo.CategoryNetworkError", "A network error occurred."));
	}
}
