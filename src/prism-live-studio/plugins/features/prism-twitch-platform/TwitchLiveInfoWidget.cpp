/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "TwitchLiveInfoWidget.h"

#include "TwitchApi.h"
#include "TwitchConfig.h"
#include "TwitchClassificationToolButton.h"
#include "TwitchErrorPresenter.h"
#include "PLSSearchLineEdit.h"
#include "PLSCategoryPopup.h"
#include "PLSCategoryDetail.h"
#include "ui_TwitchClassificationPopup.h"
#include "ui_TwitchLiveInfoWidget.h"

#include <IOutputSettingGuide.h>
#include <IOBSThemeAPI.h>
#include <InstanceManager.h>
#include <FlowLayout.h>
#include <libprism.h>
#include <libutils-api.h>

#include <QApplication>
#include <QCheckBox>
#include <QColor>
#include <QCloseEvent>
#include <QCollator>
#include <QComboBox>
#include <QEvent>
#include <QFocusEvent>
#include <QFrame>
#include <QGuiApplication>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QLocale>
#include <QMouseEvent>
#include <QNetworkReply>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QTextBoundaryFinder>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

#include <obs-module.h>

namespace {
constexpr int kMaximumTitleLength = 140;
constexpr int kMaximumTagCount = 10;
constexpr int kMaximumTagLength = 25;
constexpr int kSearchDelayMs = 500;
constexpr int kCategoryPageSize = 100;
constexpr int kVisibleSuggestionRows = 5;
constexpr int kCategoryCoverSize = PLSCategoryPopup::CoverSize;
constexpr int kStandardControlHeight = 40;
constexpr int kCategoryDetailHeight = 64;
constexpr int kChipSpacing = 8;
QString configuredLink(const QString &url, const QString &color, const QString &text)
{
	const QString target = pls::platform_url::configured(url);
	return target.isEmpty() ? text : QStringLiteral("<a href=\"%1\" style=\"color:%2;\">%3</a>").arg(target.toHtmlEscaped(), color, text);
}

constexpr int CategoryIdRole = PLSCategoryPopup::CategoryIdRole;
constexpr int CategoryNameRole = PLSCategoryPopup::CategoryNameRole;
constexpr int CategoryBoxArtUrlRole = PLSCategoryPopup::CategoryBoxArtUrlRole;
constexpr int CategoryEmptyRole = PLSCategoryPopup::CategoryEmptyRole;

void clearFlowLayout(FlowLayout *layout)
{
	if (!layout)
		return;

	while (auto *item = layout->takeAt(0)) {
		delete item->widget();
		delete item;
	}
	layout->invalidate();
}

int categoryResultsHeight(int rows)
{
	return PLSCategoryPopup::resultsHeight(rows);
}

QString moduleText(const char *key, const char *fallback)
{
	const char *value = obs_module_text(key);
	const auto translated = value ? QString::fromUtf8(value) : QString{};
	return value && *value && translated != QString::fromUtf8(key) ? translated : QString::fromUtf8(fallback);
}

QString moduleText(const QString &key, const QString &fallback)
{
	const auto utf8 = key.toUtf8();
	const char *value = obs_module_text(utf8.constData());
	const auto translated = value ? QString::fromUtf8(value) : QString{};
	return value && *value && translated != key ? translated : fallback;
}

QString themeColor(const QString &variable, QPalette::ColorGroup group, QPalette::ColorRole role)
{
	if (auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme) {
		const QColor color = theme->color(variable);
		if (color.isValid())
			return color.name(QColor::HexRgb);
	}

	return QApplication::palette().color(group, role).name(QColor::HexRgb);
}

int graphemeLength(const QString &text)
{
	QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
	finder.toStart();
	int count = 0;
	while (finder.toNextBoundary() >= 0)
		++count;
	return count;
}

QString leftGraphemes(const QString &text, int maximumLength)
{
	if (maximumLength <= 0 || text.isEmpty())
		return {};

	QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
	finder.toStart();
	int end = 0;
	for (int count = 0; count < maximumLength; ++count) {
		const int boundary = finder.toNextBoundary();
		if (boundary < 0)
			return text;
		end = boundary;
	}
	return text.left(end);
}

bool isValidTagSyntax(const QString &value)
{
	static const QRegularExpression allowed(QStringLiteral("^[\\p{L}\\p{M}\\p{N}]+$"), QRegularExpression::UseUnicodePropertiesOption);
	static const QRegularExpression visible(QStringLiteral("[\\p{L}\\p{N}]"), QRegularExpression::UseUnicodePropertiesOption);
	return !value.isEmpty() && graphemeLength(value) <= kMaximumTagLength && allowed.match(value).hasMatch() && visible.match(value).hasMatch();
}

bool containsTag(const QStringList &values, const QString &value)
{
	const QString normalizedValue = value.normalized(QString::NormalizationForm_C);
	return std::any_of(values.cbegin(), values.cend(),
			   [&normalizedValue](const QString &candidate) { return candidate.normalized(QString::NormalizationForm_C).compare(normalizedValue, Qt::CaseInsensitive) == 0; });
}

QIcon statefulIcon(const QString &normal, const QString &active = {}, const QString &selected = {}, const QString &disabled = {})
{
	QIcon icon;
	icon.addFile(normal, {}, QIcon::Normal, QIcon::Off);
	if (!active.isEmpty())
		icon.addFile(active, {}, QIcon::Active, QIcon::Off);
	if (!selected.isEmpty())
		icon.addFile(selected, {}, QIcon::Selected, QIcon::Off);
	if (!disabled.isEmpty())
		icon.addFile(disabled, {}, QIcon::Disabled, QIcon::Off);
	return icon;
}

QIcon removablePillIcon()
{
	const auto normal = QStringLiteral("libprism:images/Dark/search/ic-search-delete-normal.svg");
	return statefulIcon(normal, normal, {}, QStringLiteral("libprism:images/Dark/search/ic-search-delete-disable.svg"));
}

QIcon pressedPillIcon()
{
	return QIcon(QStringLiteral("libprism:images/Dark/search/ic-search-delete-click.svg"));
}

void initializeFieldLabel(QLabel *label, const char *key, const char *fallback, bool required = false)
{
	label->setProperty("fieldLabel", true);
	if (required) {
		PLSLiveInfo::setRequiredLabelText(label, moduleText(key, fallback));
	} else {
		label->setText(moduleText(key, fallback));
	}
}

} // namespace

TwitchLiveInfoWidget::TwitchLiveInfoWidget(std::weak_ptr<TwitchPlatform> platform, const QString &channelId, QWidget *parent)
	: PLSLiveInfo(parent),
	  m_ui(std::make_unique<Ui::TwitchLiveInfoWidget>()),
	  m_classificationPopupUi(std::make_unique<Ui::TwitchClassificationPopup>()),
	  m_platform(std::move(platform)),
	  m_channelId(channelId)
{
	initializeUi();
}

TwitchLiveInfoWidget::~TwitchLiveInfoWidget()
{
	if (m_categoryPopup) {
		m_categoryPopup->removeEventFilter(this);
		m_categoryPopup->hide();
	}
	if (m_contentClassificationPopup) {
		m_contentClassificationPopup->removeEventFilter(this);
		m_contentClassificationPopup->hide();
	}
	if (m_windowFilterInstalled && window())
		window()->removeEventFilter(this);
	unregisterSession();
	cancelRequests();
}

QIcon TwitchLiveInfoWidget::channelIcon(bool isError) const
{
	if (auto platform = m_platform.lock())
		return platform->channelIcon(isError);
	return {};
}

void TwitchLiveInfoWidget::refreshLiveInfo()
{
	if (m_busy)
		return;
	if (!m_initialized) {
		m_initialized = true;
		registerSession();
	}
	loadLiveInfo();
}

bool TwitchLiveInfoWidget::validateLiveInfo()
{
	return !(m_ui->titleEdit->text().trimmed().isEmpty());
}

bool TwitchLiveInfoWidget::hasLiveInfoChanges() const
{
	return m_loaded && m_hasSavedDraft && !liveInfoEquals(collectDraft(), m_savedDraft);
}

void TwitchLiveInfoWidget::saveLiveInfo(bool isPrepareLive)
{
	Q_UNUSED(isPrepareLive);
	saveDraft();
}

void TwitchLiveInfoWidget::cancelPendingLiveInfoRequests()
{
	cancelRequests();
}

void TwitchLiveInfoWidget::initializeUi()
{
	m_ui->setupUi(this);
	m_ui->tagSearch->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	m_ui->tagSearch->setFixedHeight(kStandardControlHeight);
	QSizePolicy chipContainerPolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
	chipContainerPolicy.setHeightForWidth(true);
	m_ui->tagChipWidget->setSizePolicy(chipContainerPolicy);
	m_ui->classClassificationWidget->setSizePolicy(chipContainerPolicy);
	m_tagFlowLayout = new FlowLayout(m_ui->tagChipWidget, 0, kChipSpacing, kChipSpacing);
	m_tagFlowLayout->setContentsMargins(0, 4, 0, 0);
	m_classificationFlowLayout = new FlowLayout(m_ui->classClassificationWidget, 0, kChipSpacing, kChipSpacing);
	m_classificationFlowLayout->setContentsMargins(0, 0, 0, 0);
	m_ui->tagChipWidget->hide();
	m_ui->classClassificationWidget->hide();

	initializeFieldLabel(m_ui->titleFieldLabel, "Twitch.LiveInfo.Title", "Title", true);
	initializeFieldLabel(m_ui->categoryFieldLabel, "Twitch.LiveInfo.Category", "Category");
	initializeFieldLabel(m_ui->tagsFieldLabel, "Twitch.LiveInfo.Tags", "Tags");
	initializeFieldLabel(m_ui->languageFieldLabel, "Twitch.LiveInfo.Language", "Stream Language");
	initializeFieldLabel(m_ui->classificationFieldLabel, "Twitch.LiveInfo.CCL", "Content Classification");
	initializeFieldLabel(m_ui->brandedFieldLabel, "Twitch.LiveInfo.Branded", "Branded Content");
	if (auto *guideWidget = createOutputSettingGuideButton(this, moduleText("Twitch.LiveInfo.OutputGuide", "Output setting guide"))) {
		m_ui->mainLayout->insertWidget(0, guideWidget, 0, Qt::AlignRight);
	}
	m_ui->titleEdit->setPlaceholderText(moduleText("Twitch.LiveInfo.TitlePlaceholder", "Enter a title (required, up to 140 characters)"));
	m_ui->categorySearch->setPlaceholderText(moduleText("Twitch.LiveInfo.CategoryPlaceholder", "Search for a category"));
	m_ui->tagSearch->setPlaceholderText(moduleText("Twitch.LiveInfo.TagsPlaceholder", "Use Enter after each tag"));
	m_ui->tagLimitLabel->setText(moduleText("Twitch.LiveInfo.TagsLimit", "Add up to 10 tags. Each tag can be 25 characters long with no spaces or special characters."));
	updateTagCharacterCount();
	m_ui->contentClassificationButton->setText(moduleText("Twitch.LiveInfo.CCLPlaceholder", "Select content labels"));
	const auto highlightColor = themeColor(QStringLiteral("--highlight_color"), QPalette::Active, QPalette::Link);
	const auto classificationHelpLink = configuredLink(g_plsTwitchContentClassificationHelpUrl, highlightColor, moduleText("Twitch.LiveInfo.CCL.HelpLink", "Learn more").toHtmlEscaped());
	m_ui->classificationHelpLabel->setText(
		moduleText("Twitch.LiveInfo.CCL.HelpTemplate", "You are required to disclose if your content is not suitable for certain viewers. %1").arg(classificationHelpLink));

	connect(
		m_ui->titleEdit, &QLineEdit::textChanged, this,
		[this]() {
			if (pls_is_app_exiting())
				return;
			const bool truncated = enforceTitleLimit();
			const bool titleEmpty = m_ui->titleEdit->text().trimmed().isEmpty();
			m_titleEmpty = titleEmpty;
			if (truncated)
				TwitchErrorPresenter::show(window(), QStringLiteral("Twitch.LiveInfo.TitleLengthExceeded"), QStringLiteral("You can enter up to 140 characters for Twitch titles."));
		},
		Qt::QueuedConnection);
	enforceTitleLimit();

	m_categoryModel = new QStandardItemModel(this);
	// Window flags are runtime behavior; the popup layout and delegate are shared by libprism.
	m_categoryPopup = new PLSCategoryPopup(this, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
	m_categoryPopup->setAttribute(Qt::WA_StyledBackground, true);
	m_categoryPopup->setAttribute(Qt::WA_ShowWithoutActivating, true);
	m_categoryPopup->setWindowFlag(Qt::WindowDoesNotAcceptFocus, true);
	m_categoryPopup->setFocusPolicy(Qt::NoFocus);
	m_categoryPopup->setFocusProxy(m_ui->categorySearch);
	m_categoryPopup->resultsView()->setModel(m_categoryModel);
	m_categoryPopup->resultsView()->setFocusPolicy(Qt::NoFocus);
	m_categoryPopup->resultsView()->setFocusProxy(m_ui->categorySearch);
	m_categoryPopup->hide();
	m_categoryPopup->installEventFilter(this);
	m_ui->categorySearch->installEventFilter(this);
	m_ui->categoryDetail->removeButton()->setToolTip(moduleText("Twitch.LiveInfo.Category", "Category"));
	setCategoryDetailVisible(false);

	m_categoryTimer = new QTimer(this);
	m_categoryTimer->setSingleShot(true);
	m_categoryTimer->setInterval(kSearchDelayMs);
	connect(m_categoryTimer, &QTimer::timeout, this, &TwitchLiveInfoWidget::startCategorySearch);
	connect(m_ui->categorySearch, &QLineEdit::textChanged, this, &TwitchLiveInfoWidget::scheduleCategorySearch);
	connect(m_ui->categorySearch, &PLSSearchLineEdit::searchTriggered, this, [this]() {
		m_categoryPopupDismissed = false;
		scheduleCategorySearch();
	});

	connect(qApp, &QApplication::focusChanged, this, [this](QWidget *old, QWidget *focused) {
		if (old == m_ui->categorySearch && focused != m_ui->categorySearch) {
			m_ui->categorySearch->clear();
		} else if (!m_categoryPopup->isVisible() || focused == m_ui->categorySearch || focused == m_categoryPopup || (focused && m_categoryPopup->isAncestorOf(focused)))
			return;

		hideCategoryPopup();
	});
	connect(m_ui->categoryDetail->removeButton(), &QToolButton::clicked, this, &TwitchLiveInfoWidget::clearCategory);
	connect(m_categoryPopup->resultsView(), &QListView::clicked, this, [this](const QModelIndex &index) {
		if (!index.isValid() || index.data(CategoryEmptyRole).toBool())
			return;
		selectCategory({index.data(CategoryIdRole).toString(), index.data(CategoryNameRole).toString(), index.data(CategoryBoxArtUrlRole).toString()},
			       qvariant_cast<QPixmap>(index.data(Qt::DecorationRole)));
	});

	connect(m_ui->tagSearch, &QLineEdit::textChanged, this, &TwitchLiveInfoWidget::updateTagCharacterCount, Qt::QueuedConnection);
	connect(m_ui->tagSearch, &QLineEdit::returnPressed, this, &TwitchLiveInfoWidget::addTagFromSearch);
	refreshTagChips();

	const QStringList codes = {QStringLiteral("ar"), QStringLiteral("bg"), QStringLiteral("zh"), QStringLiteral("cs"), QStringLiteral("da"), QStringLiteral("nl"), QStringLiteral("en"),
				   QStringLiteral("fi"), QStringLiteral("fr"), QStringLiteral("de"), QStringLiteral("el"), QStringLiteral("hu"), QStringLiteral("it"), QStringLiteral("ja"),
				   QStringLiteral("ko"), QStringLiteral("no"), QStringLiteral("pl"), QStringLiteral("pt"), QStringLiteral("ro"), QStringLiteral("ru"), QStringLiteral("sk"),
				   QStringLiteral("es"), QStringLiteral("sv"), QStringLiteral("th"), QStringLiteral("tr"), QStringLiteral("uk"), QStringLiteral("vi")};
	QList<QPair<QString, QString>> languages;
	for (const auto &code : codes) {
		const QLocale locale(code);
		QString name = locale.nativeLanguageName();
		if (name.isEmpty())
			name = QLocale::languageToString(locale.language());
		languages.append({name, code});
	}
	QCollator collator;
	collator.setNumericMode(true);
	std::sort(languages.begin(), languages.end(), [&collator](const auto &left, const auto &right) { return collator.compare(left.first, right.first) < 0; });
	for (const auto &language : languages)
		m_ui->languageCombo->addItem(language.first, language.second);
	m_ui->languageCombo->addItem(moduleText("Twitch.LiveInfo.LanguageOther", "Other"), QStringLiteral("other"));

	connect(m_ui->contentClassificationButton, &TwitchClassificationToolButton::clicked, this, &TwitchLiveInfoWidget::toggleClassificationPopup);
	m_ui->contentClassificationButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	buildClassificationPopup();

	const auto guidelinesText = moduleText("Twitch.LiveInfo.Branded.Guidelines", "Help Center Article").toHtmlEscaped();
	const auto termsText = moduleText("Twitch.LiveInfo.Branded.Terms", "Terms of Service").toHtmlEscaped();
	const auto guidelinesLink = configuredLink(g_plsTwitchBrandedContentHelpUrl, highlightColor, guidelinesText);
	const auto termsLink = configuredLink(g_plsTwitchTermsUrl, highlightColor, termsText);
	m_ui->brandedContentLabel->setText(
		moduleText("Twitch.LiveInfo.Branded.Template", "Let viewers know if your stream features branded content. To learn more, view our %1 and our %2.").arg(guidelinesLink, termsLink));

	pls_use_css(this, {QStringLiteral("PLSLiveInfoTwitch")}, {QStringLiteral("PLSSearchLineEdit")});
}

void TwitchLiveInfoWidget::showEvent(QShowEvent *event)
{
	PLSLiveInfo::showEvent(event);
	if (!m_windowFilterInstalled && window()) {
		window()->installEventFilter(this);
		m_windowFilterInstalled = true;
	}
	if (!m_initialized) {
		m_initialized = true;
		registerSession();
		loadLiveInfo();
	}
}

void TwitchLiveInfoWidget::resizeEvent(QResizeEvent *event)
{
	PLSLiveInfo::resizeEvent(event);
	hideCategoryPopup();
	if (m_contentClassificationPopup)
		m_contentClassificationPopup->hide();
	if (m_ui->categoryDetail->isVisible() && !m_draft.category.name.isEmpty()) {
		pls_async_call(this, [this]() { updateCategoryNameLabel(m_draft.category.name); });
	}
}

void TwitchLiveInfoWidget::closeEvent(QCloseEvent *event)
{
	if (m_busy && !pls_is_app_exiting()) {
		event->ignore();
		return;
	}
	unregisterSession();
	cancelRequests();
	PLSLiveInfo::closeEvent(event);
}

bool TwitchLiveInfoWidget::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == m_categoryPopup && event->type() == QEvent::Hide)
		m_categoryPopupDismissed = true;
	if (watched == m_categoryPopup && (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease || event->type() == QEvent::ShortcutOverride)) {
		QApplication::sendEvent(m_ui->categorySearch, event);
		return true;
	}
	if (watched == m_ui->categorySearch) {
		if (event->type() == QEvent::FocusIn)
			m_categoryPopupDismissed = false;
		if (event->type() == QEvent::KeyPress) {
			auto *keyEvent = static_cast<QKeyEvent *>(event);
			if (keyEvent->key() == Qt::Key_Escape && m_categoryPopup->isVisible()) {
				hideCategoryPopup();
				return true;
			}
			if ((keyEvent->key() == Qt::Key_Up || keyEvent->key() == Qt::Key_Down) && m_categoryPopup->isVisible() && m_categoryModel->rowCount() > 0) {
				int row = m_categoryPopup->resultsView()->currentIndex().row();
				if (row < 0)
					row = 0;
				else if (keyEvent->key() == Qt::Key_Down)
					row = std::min(row + 1, m_categoryModel->rowCount() - 1);
				else
					row = std::max(row - 1, 0);
				const auto index = m_categoryModel->index(row, 0);
				if (!index.data(CategoryEmptyRole).toBool()) {
					m_categoryPopup->resultsView()->setCurrentIndex(index);
					m_categoryPopup->resultsView()->scrollTo(index);
				}
				return true;
			}
			if ((keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) && m_categoryPopup->isVisible()) {
				const auto index = m_categoryPopup->resultsView()->currentIndex();
				if (index.isValid() && !index.data(CategoryEmptyRole).toBool()) {
					selectCategory({index.data(CategoryIdRole).toString(), index.data(CategoryNameRole).toString(), index.data(CategoryBoxArtUrlRole).toString()},
						       qvariant_cast<QPixmap>(index.data(Qt::DecorationRole)));
					return true;
				}
			}
		}
	}
	if (auto *pill = qobject_cast<QPushButton *>(watched); pill && (pill->property("tagPill").toBool() || pill->property("classificationPill").toBool())) {
		if (event->type() == QEvent::MouseButtonPress)
			pill->setIcon(pressedPillIcon());
		else if (event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::Leave)
			pill->setIcon(removablePillIcon());
	}
	if (watched == m_contentClassificationPopup && event->type() == QEvent::MouseButtonPress) {
		const auto *mouseEvent = static_cast<QMouseEvent *>(event);
		const QPoint buttonPosition = m_ui->contentClassificationButton->mapFromGlobal(mouseEvent->globalPosition().toPoint());
		if (m_ui->contentClassificationButton->rect().contains(buttonPosition))
			m_contentClassificationPopup->setAttribute(Qt::WA_NoMouseReplay);
	}
	if (watched == m_contentClassificationPopup && event->type() == QEvent::Hide) {
		m_ui->contentClassificationButton->setProperty("expanded", false);
		m_ui->contentClassificationButton->update();
		pls_flush_style(m_ui->contentClassificationButton);
	}
	if (watched == window()) {
		if (event->type() == QEvent::WindowDeactivate || event->type() == QEvent::Hide || event->type() == QEvent::Move || event->type() == QEvent::Resize) {
			hideCategoryPopup();
			if (m_contentClassificationPopup)
				m_contentClassificationPopup->hide();
		}
		if (!m_busy && event->type() == QEvent::Close)
			cancelRequests();
	}
	return PLSLiveInfo::eventFilter(watched, event);
}

void TwitchLiveInfoWidget::loadLiveInfo()
{
	m_categorySearchFailed = false;
	auto platform = m_platform.lock();
	if (!platform) {
		TwitchApiError apiError;
		apiError.operation = QStringLiteral("load_live_info");
		apiError.prismCode = QStringLiteral("Twitch.Error.PlatformUnavailable");
		reportFatalError(apiError);
		return;
	}

	setBusy(true, moduleText("Twitch.LiveInfo.Loading", "Loading live information..."));
	const quint64 generation = ++m_lifetimeGeneration;
	QPointer<TwitchLiveInfoWidget> guard(this);
	const char *obsLocale = obs_get_locale();
	const QString locale = obsLocale && *obsLocale ? QString::fromUtf8(obsLocale) : QString{};
	platform->loadLiveInfo(
		m_channelId, locale,
		[guard, generation](const TwitchLiveInfoBundle &bundle) {
			if (!guard || generation != guard->m_lifetimeGeneration)
				return;
			guard->applyLiveInfo(bundle);
		},
		[guard, generation](const TwitchApiError &apiError) {
			if (!guard || generation != guard->m_lifetimeGeneration)
				return;
			guard->reportFatalError(apiError);
		});
}

void TwitchLiveInfoWidget::applyLiveInfo(const TwitchLiveInfoBundle &bundle)
{
	m_draft = bundle.liveInfo;
	m_classificationCatalog = bundle.contentClassificationLabels;
	{
		const QSignalBlocker blocker(m_ui->titleEdit);
		m_ui->titleEdit->setText(leftGraphemes(m_draft.title, kMaximumTitleLength));
	}
	enforceTitleLimit();
	m_titleEmpty = m_ui->titleEdit->text().trimmed().isEmpty();
	if (m_draft.category.id.isEmpty())
		clearCategory();
	else
		selectCategory(m_draft.category);

	m_tags = m_draft.tags.mid(0, kMaximumTagCount);
	refreshTagChips();
	int languageIndex = m_ui->languageCombo->findData(m_draft.broadcasterLanguage);
	if (languageIndex < 0)
		languageIndex = m_ui->languageCombo->findData(QStringLiteral("other"));
	if (languageIndex >= 0)
		m_ui->languageCombo->setCurrentIndex(languageIndex);
	buildClassificationPopup();
	for (auto iterator = m_classificationChecks.cbegin(); iterator != m_classificationChecks.cend(); ++iterator) {
		const QSignalBlocker blocker(iterator.value());
		iterator.value()->setChecked(m_draft.contentClassificationLabelIds.contains(iterator.key()));
	}
	updateClassificationSummary();
	m_ui->brandedContentCheck->setChecked(m_draft.brandedContent);
	m_loaded = true;
	m_savedDraft = collectDraft();
	m_hasSavedDraft = true;
	m_categorySearchFailed = false;
	setBusy(false);
	emit liveInfoOperationFinished(true, {});
}

void TwitchLiveInfoWidget::setBusy(bool busy, const QString &message, bool showLoadingView)
{
	if (m_busy == busy) {
		return;
	}
	m_busy = busy;
	if (busy) {
		hideCategoryPopup();
		m_contentClassificationPopup->hide();
		if (showLoadingView) {
			showLoading();
		}
	} else {
		hideLoading();
	}
}

void TwitchLiveInfoWidget::cancelRequests()
{
	hideCategoryPopup();
	++m_lifetimeGeneration;
	++m_categorySearchSequence;
	++m_categoryCoverSequence;
	if (m_categoryTimer)
		m_categoryTimer->stop();
	if (auto platform = m_platform.lock())
		platform->cancelCategorySearch();
}

void TwitchLiveInfoWidget::registerSession()
{
	if (m_liveInfoSessionId != 0)
		return;
	if (auto platform = m_platform.lock()) {
		QPointer<TwitchLiveInfoWidget> guard(this);
		m_liveInfoSessionId = platform->registerLiveInfoSession([guard](const TwitchApiError &apiError) {
			if (guard)
				guard->reportFatalError(apiError);
		});
	}
}

void TwitchLiveInfoWidget::unregisterSession()
{
	if (m_liveInfoSessionId == 0)
		return;
	if (auto platform = m_platform.lock())
		platform->closeLiveInfoSession(m_liveInfoSessionId);
	m_liveInfoSessionId = 0;
}

bool TwitchLiveInfoWidget::enforceTitleLimit()
{
	if (m_updatingTitle)
		return false;
	m_updatingTitle = true;
	const QString title = m_ui->titleEdit->text();
	const int count = graphemeLength(title);
	bool truncated = false;
	if (count > kMaximumTitleLength) {
		const auto limited = leftGraphemes(title, kMaximumTitleLength);
		const QSignalBlocker blocker(m_ui->titleEdit);
		m_ui->titleEdit->setText(limited);
		m_ui->titleEdit->setCursorPosition(limited.size());
		truncated = true;
	}
	m_updatingTitle = false;
	return truncated;
}

QString TwitchLiveInfoWidget::validationError() const
{
	if (m_ui->titleEdit->text().trimmed().isEmpty())
		return moduleText("Twitch.LiveInfo.TitleRequired", "Enter a title.");
	return {};
}

TwitchLiveInfoState TwitchLiveInfoWidget::collectDraft() const
{
	TwitchLiveInfoState draft;
	draft.title = m_ui->titleEdit->text().trimmed();
	draft.category = m_draft.category;
	draft.tags = m_tags;
	draft.broadcasterLanguage = m_ui->languageCombo->currentData().toString();
	for (auto iterator = m_classificationChecks.cbegin(); iterator != m_classificationChecks.cend(); ++iterator) {
		if (iterator.value()->isChecked())
			draft.contentClassificationLabelIds.append(iterator.key());
	}
	draft.brandedContent = m_ui->brandedContentCheck->isChecked();
	return draft;
}

void TwitchLiveInfoWidget::saveDraft()
{
	if (m_busy || !m_loaded)
		return;

	auto platform = m_platform.lock();
	if (!platform) {
		TwitchApiError apiError;
		apiError.operation = QStringLiteral("save_live_info");
		apiError.prismCode = QStringLiteral("Twitch.Error.PlatformUnavailable");
		reportSaveError(apiError);
		return;
	}
	m_draft = collectDraft();
	setBusy(true, {}, false);
	const quint64 generation = m_lifetimeGeneration;
	QPointer<TwitchLiveInfoWidget> guard(this);
	platform->saveLiveInfo(
		m_channelId, m_draft,
		[guard, generation]() {
			if (!guard || generation != guard->m_lifetimeGeneration)
				return;
			guard->setBusy(false);
			guard->m_savedDraft = guard->m_draft;
			guard->m_hasSavedDraft = true;
			emit guard->liveInfoOperationFinished(true, {});
		},
		[guard, generation](const TwitchApiError &apiError) {
			if (!guard || generation != guard->m_lifetimeGeneration)
				return;
			guard->reportSaveError(apiError);
		});
}

void TwitchLiveInfoWidget::scheduleCategorySearch()
{
	if (!m_loaded || m_busy)
		return;
	m_categoryTimer->stop();
	hideCategoryPopup();
	m_categoryPopupDismissed = false;
	++m_categorySearchSequence;
	if (auto platform = m_platform.lock())
		platform->cancelCategorySearch();
	m_categoryModel->clear();
	if (m_ui->categorySearch->text().trimmed().isEmpty())
		return;
	m_categoryTimer->start();
}

void TwitchLiveInfoWidget::startCategorySearch()
{
	if (!m_loaded || m_busy)
		return;
	m_categoryTimer->stop();
	const QString query = m_ui->categorySearch->text().trimmed();
	if (query.isEmpty()) {
		hideCategoryPopup();
		m_categoryModel->clear();
		return;
	}
	auto platform = m_platform.lock();
	if (!platform) {
		TwitchErrorPresenter::show(window(), QStringLiteral("Twitch.Error.PlatformUnavailable"), QStringLiteral("Twitch is currently unavailable."));
		return;
	}
	const quint64 sequence = ++m_categorySearchSequence;
	m_categoryModel->clear();
	auto *loadingItem = new QStandardItem(moduleText("Twitch.LiveInfo.Loading", "Loading live information..."));
	loadingItem->setData(true, CategoryEmptyRole);
	loadingItem->setFlags(Qt::NoItemFlags);
	m_categoryModel->appendRow(loadingItem);
	m_categoryPopup->resultsView()->setFixedHeight(categoryResultsHeight(1));
	showCategoryPopup();
	QPointer<TwitchLiveInfoWidget> guard(this);
	platform->searchCategories(
		query, kCategoryPageSize,
		[guard, sequence](const QList<TwitchCategory> &categories) {
			if (!guard || sequence != guard->m_categorySearchSequence)
				return;
			guard->showCategoryResults(categories, sequence);
			if (guard->m_categorySearchFailed) {
				guard->m_categorySearchFailed = false;
				emit guard->liveInfoOperationFinished(true, {});
			}
		},
		[guard, sequence](const TwitchApiError &apiError) {
			if (!guard || sequence != guard->m_categorySearchSequence || apiError.networkError == QNetworkReply::OperationCanceledError)
				return;
			guard->hideCategoryPopup();
			guard->m_categoryModel->clear();
			const QString code = guard->errorCode(apiError, QStringLiteral("search"));
			const QString message = moduleText(code, moduleText("Twitch.Error.Search", "Unable to search Twitch information."));
			guard->m_categorySearchFailed = true;
			emit guard->liveInfoOperationFinished(false, message, isTwitchTokenExpiredError(apiError));
		});
}

void TwitchLiveInfoWidget::showCategoryPopup()
{
	if (!m_categoryPopup || m_categoryPopupDismissed || m_categoryModel->rowCount() == 0)
		return;
	m_categoryPopup->showFor(m_ui->categorySearch);
}

void TwitchLiveInfoWidget::hideCategoryPopup()
{
	if (m_categoryPopup)
		m_categoryPopup->hide();
}

void TwitchLiveInfoWidget::showCategoryResults(const QList<TwitchCategory> &categories, quint64 sequence)
{
	m_categoryModel->clear();
	if (categories.isEmpty()) {
		auto *emptyItem = new QStandardItem(moduleText("Twitch.LiveInfo.CategoryEmpty", "No categories were found."));
		emptyItem->setData(true, CategoryEmptyRole);
		emptyItem->setFlags(Qt::NoItemFlags);
		m_categoryModel->appendRow(emptyItem);
	} else {
		for (const auto &category : categories) {
			auto *item = new QStandardItem(category.name);
			item->setData(category.id, CategoryIdRole);
			item->setData(category.name, CategoryNameRole);
			item->setData(category.boxArtUrl, CategoryBoxArtUrlRole);
			item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
			m_categoryModel->appendRow(item);
			if (category.boxArtUrl.isEmpty())
				continue;
			if (auto platform = m_platform.lock()) {
				QPointer<TwitchLiveInfoWidget> guard(this);
				platform->loadCategoryCover(
					category.boxArtUrl, QSize(kCategoryCoverSize, kCategoryCoverSize),
					[guard, sequence, categoryId = category.id](const QPixmap &pixmap) {
						if (!guard || sequence != guard->m_categorySearchSequence || pixmap.isNull())
							return;
						for (int row = 0; row < guard->m_categoryModel->rowCount(); ++row) {
							auto *modelItem = guard->m_categoryModel->item(row);
							if (modelItem && modelItem->data(CategoryIdRole).toString() == categoryId) {
								modelItem->setData(pixmap, Qt::DecorationRole);
								break;
							}
						}
					},
					[](const TwitchApiError &) {});
			}
		}
	}
	const int visibleRows = std::max(1, std::min(kVisibleSuggestionRows, m_categoryModel->rowCount()));
	m_categoryPopup->resultsView()->setFixedHeight(categoryResultsHeight(visibleRows));
	if (!categories.isEmpty())
		m_categoryPopup->resultsView()->setCurrentIndex(m_categoryModel->index(0, 0));
	showCategoryPopup();
}

void TwitchLiveInfoWidget::updateCategoryNameLabel(const QString &categoryName)
{
	m_ui->categoryDetail->setCategoryName(categoryName);
}

void TwitchLiveInfoWidget::selectCategory(const TwitchCategory &category, const QPixmap &cover)
{
	m_categoryTimer->stop();
	++m_categorySearchSequence;
	if (auto platform = m_platform.lock())
		platform->cancelCategorySearch();
	m_draft.category = category;
	hideCategoryPopup();
	m_ui->categorySearch->clear();
	updateCategoryNameLabel(category.name);
	m_ui->categoryDetail->coverLabel()->setPixmap({});
	m_ui->categoryDetail->coverLabel()->setText(category.name.left(1).toUpper());
	setCategoryDetailVisible(true);
	if (!cover.isNull()) {
		m_ui->categoryDetail->coverLabel()->setText({});
		m_ui->categoryDetail->coverLabel()->setPixmap(PLSCategoryDetail::circularPixmap(cover, QSize(kCategoryCoverSize, kCategoryCoverSize)));
	}
	requestCategoryCover(category, m_ui->categoryDetail->coverLabel(), ++m_categoryCoverSequence);
}

void TwitchLiveInfoWidget::clearCategory()
{
	m_categoryTimer->stop();
	++m_categorySearchSequence;
	++m_categoryCoverSequence;
	if (auto platform = m_platform.lock())
		platform->cancelCategorySearch();
	m_draft.category = {};
	hideCategoryPopup();
	m_categoryModel->clear();
	m_ui->categorySearch->clear();
	setCategoryDetailVisible(false);
	if (m_loaded)
		m_ui->categorySearch->setFocus();
}

void TwitchLiveInfoWidget::setCategoryDetailVisible(bool visible)
{
	m_ui->categoryFieldLabel->setFixedHeight(visible ? kCategoryDetailHeight : kStandardControlHeight);
	m_ui->categorySearch->setVisible(!visible);
	m_ui->categoryDetail->setVisible(visible);
}

void TwitchLiveInfoWidget::requestCategoryCover(const TwitchCategory &category, QLabel *target, quint64 sequence)
{
	if (category.boxArtUrl.isEmpty() || !target)
		return;
	if (auto platform = m_platform.lock()) {
		QPointer<TwitchLiveInfoWidget> guard(this);
		QPointer<QLabel> targetGuard(target);
		platform->loadCategoryCover(
			category.boxArtUrl, QSize(kCategoryCoverSize, kCategoryCoverSize),
			[guard, targetGuard, sequence, categoryId = category.id](const QPixmap &pixmap) {
				if (!guard || !targetGuard || sequence != guard->m_categoryCoverSequence || guard->m_draft.category.id != categoryId || pixmap.isNull())
					return;
				targetGuard->setText({});
				targetGuard->setPixmap(PLSCategoryDetail::circularPixmap(pixmap, QSize(kCategoryCoverSize, kCategoryCoverSize)));
			},
			[](const TwitchApiError &) {});
	}
}

void TwitchLiveInfoWidget::addTag(const QString &rawValue)
{
	QString value = rawValue.normalized(QString::NormalizationForm_C).trimmed();
	if (value.isEmpty())
		return;
	if (!isValidTagSyntax(value)) {
		TwitchErrorPresenter::show(window(), QStringLiteral("Twitch.LiveInfo.TagInvalid"),
					   QStringLiteral("Tags can contain up to 25 characters and cannot contain spaces or special characters."));
		return;
	}
	if (containsTag(m_tags, value)) {
		TwitchErrorPresenter::show(window(), QStringLiteral("Twitch.LiveInfo.TagDuplicate"), QStringLiteral("This tag has already been added."));
		return;
	}
	if (m_tags.size() >= kMaximumTagCount) {
		TwitchErrorPresenter::show(window(), QStringLiteral("Twitch.LiveInfo.TagsLimit"),
					   QStringLiteral("Add up to 10 tags. Each tag can be 25 characters long with no spaces or special characters."));
		return;
	}
	m_tags.append(value);
	m_ui->tagSearch->clear();
	refreshTagChips();
}

void TwitchLiveInfoWidget::addTagFromSearch()
{
	addTag(m_ui->tagSearch->text());
}

void TwitchLiveInfoWidget::removeTag(const QString &value)
{
	for (int index = m_tags.size() - 1; index >= 0; --index) {
		if (m_tags.at(index).compare(value, Qt::CaseInsensitive) == 0)
			m_tags.removeAt(index);
	}
	refreshTagChips();
}

void TwitchLiveInfoWidget::refreshTagChips()
{
	if (!m_tagFlowLayout)
		return;

	setUpdatesEnabled(false);

	clearFlowLayout(m_tagFlowLayout);

	for (const auto &tag : std::as_const(m_tags)) {
		auto *chip = new QPushButton(tag, m_ui->tagChipWidget);
		chip->setProperty("tagPill", true);
		chip->setAutoDefault(false);
		chip->setDefault(false);
		chip->setFocusPolicy(Qt::NoFocus);
		chip->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
		chip->setLayoutDirection(Qt::RightToLeft);
		chip->setToolTip(tag);
		chip->setIcon(removablePillIcon());
		chip->installEventFilter(this);
		connect(chip, &QPushButton::clicked, this, [this, tag]() { removeTag(tag); }, Qt::QueuedConnection);
		m_tagFlowLayout->addWidget(chip);
	}

	m_ui->tagChipWidget->setVisible(!m_tags.isEmpty());
	m_tagFlowLayout->invalidate();
	m_ui->tagChipWidget->updateGeometry();
	m_ui->verticalLayout_3->invalidate();
	m_ui->formLayout_3->invalidate();
	m_ui->formLayout_3->activate();
	setUpdatesEnabled(true);
	update();
}

void TwitchLiveInfoWidget::buildClassificationPopup()
{
	if (!m_contentClassificationPopup) {
		// Window flags are runtime behavior; the popup's editable layout lives in TwitchClassificationPopup.ui.
		m_contentClassificationPopup = new QFrame(this, Qt::Popup | Qt::FramelessWindowHint);
		m_classificationPopupUi->setupUi(m_contentClassificationPopup);
		const auto highlightColor = themeColor(QStringLiteral("--highlight_color"), QPalette::Active, QPalette::Link);
		const auto guideLink = configuredLink(g_plsTwitchContentClassificationHelpUrl, highlightColor, moduleText("Twitch.LiveInfo.CCL.GuideLink", "our guidelines").toHtmlEscaped());
		m_classificationPopupUi->contentClassificationGuideLabel->setText(
			moduleText("Twitch.LiveInfo.CCL.GuideTemplate", "Learn more about these definitions and what is allowed in %1.").arg(guideLink));
		m_contentClassificationPopup->setAttribute(Qt::WA_StyledBackground, true);
		m_contentClassificationPopup->installEventFilter(this);
	}
	if (!m_classificationChecks.isEmpty() || m_classificationCatalog.isEmpty())
		return;
	auto *optionsLayout = qobject_cast<QVBoxLayout *>(m_classificationPopupUi->contentClassificationContent->layout());
	for (const auto &classification : std::as_const(m_classificationCatalog)) {
		if (classification.id == QStringLiteral("MatureGame"))
			continue;
		auto *row = new QWidget(m_classificationPopupUi->contentClassificationContent);
		row->setObjectName(QStringLiteral("contentClassificationRow"));
		row->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
		row->setAttribute(Qt::WA_StyledBackground, true);
		row->setAttribute(Qt::WA_Hover, true);
		auto *rowLayout = new QVBoxLayout(row);
		rowLayout->setContentsMargins(8, 8, 8, 8);
		rowLayout->setSpacing(4);
		auto *check = new QCheckBox(classification.name, row);
		check->setObjectName(QStringLiteral("contentClassificationCheck"));
		check->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
		check->setToolTip(classification.name);
		rowLayout->addWidget(check);
		auto *description = new QLabel(classification.description, row);
		description->setObjectName(QStringLiteral("contentClassificationDescription"));
		description->setWordWrap(true);
		description->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
		rowLayout->addWidget(description);
		optionsLayout->addWidget(row);
		m_classificationChecks.insert(classification.id, check);
		connect(check, &QCheckBox::toggled, this, &TwitchLiveInfoWidget::updateClassificationSummary);
	}
	optionsLayout->addStretch();
}

void TwitchLiveInfoWidget::toggleClassificationPopup()
{
	if (m_contentClassificationPopup->isVisible()) {
		m_contentClassificationPopup->hide();
		return;
	}
	if (m_busy || m_classificationChecks.isEmpty())
		return;
	hideCategoryPopup();
	const int requestedWidth = m_ui->contentClassificationButton->width();
	const QRect available = m_ui->contentClassificationButton->screen() ? m_ui->contentClassificationButton->screen()->availableGeometry() : QGuiApplication::primaryScreen()->availableGeometry();
	const int width = std::min(requestedWidth, available.width());
	m_contentClassificationPopup->setFixedWidth(width);
	m_classificationPopupUi->contentClassificationContent->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
	m_classificationPopupUi->classificationOptionsLayout->invalidate();
	m_classificationPopupUi->classificationOptionsLayout->activate();
	const int contentHeight = m_classificationPopupUi->contentClassificationContent->sizeHint().height();
	const int scrollHeight = std::min(320, contentHeight);
	m_classificationPopupUi->contentClassificationScroll->setFixedHeight(scrollHeight);
	const int guideHeight = m_classificationPopupUi->contentClassificationGuideLabel->sizeHint().height();
	const int requestedHeight = std::min(360, guideHeight + 8 + scrollHeight + 2 * 7 + 2);
	QPoint position = m_ui->contentClassificationButton->mapToGlobal(QPoint(0, m_ui->contentClassificationButton->height()));
	const int height = std::min(requestedHeight, available.height());
	if (position.y() + height > available.bottom() + 1)
		position.setY(m_ui->contentClassificationButton->mapToGlobal(QPoint(0, 0)).y() - height);
	position.setX(std::clamp(position.x(), available.left(), std::max(available.left(), available.right() - width + 1)));
	position.setY(std::clamp(position.y(), available.top(), std::max(available.top(), available.bottom() - height + 1)));
	m_contentClassificationPopup->setFixedSize(width, height);
	m_classificationPopupUi->classificationPopupLayout->invalidate();
	m_classificationPopupUi->classificationPopupLayout->activate();
	m_contentClassificationPopup->move(position);
	m_ui->contentClassificationButton->setProperty("expanded", true);
	m_ui->contentClassificationButton->update();
	pls_flush_style(m_ui->contentClassificationButton);
	m_contentClassificationPopup->show();
	m_contentClassificationPopup->raise();
}

void TwitchLiveInfoWidget::updateClassificationSummary()
{
	int selected = 0;
	QString onlyName;
	for (const auto &classification : std::as_const(m_classificationCatalog)) {
		const auto check = m_classificationChecks.value(classification.id);
		if (check && check->isChecked()) {
			++selected;
			onlyName = classification.name;
		}
	}
	if (selected == 0)
		m_ui->contentClassificationButton->setText(moduleText("Twitch.LiveInfo.CCLPlaceholder", "Select content labels"));
	else if (selected == 1)
		m_ui->contentClassificationButton->setText(onlyName);
	else
		m_ui->contentClassificationButton->setText(moduleText("Twitch.LiveInfo.CCLSelected", "%1 selected").arg(selected));
	m_ui->contentClassificationButton->update();
	refreshClassificationChips();
}

void TwitchLiveInfoWidget::removeClassification(const QString &classificationId)
{
	if (auto *check = m_classificationChecks.value(classificationId); check && check->isChecked())
		check->setChecked(false);
}

void TwitchLiveInfoWidget::refreshClassificationChips()
{
	if (!m_classificationFlowLayout)
		return;

	setUpdatesEnabled(false);

	clearFlowLayout(m_classificationFlowLayout);

	for (const auto &classification : std::as_const(m_classificationCatalog)) {
		const auto *check = m_classificationChecks.value(classification.id);
		if (!check || !check->isChecked())
			continue;

		auto *chip = new QPushButton(classification.name, m_ui->classClassificationWidget);
		chip->setProperty("classificationPill", true);
		chip->setAutoDefault(false);
		chip->setDefault(false);
		chip->setFocusPolicy(Qt::NoFocus);
		chip->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
		chip->setLayoutDirection(Qt::RightToLeft);
		chip->setToolTip(classification.name);
		chip->setIcon(removablePillIcon());
		chip->installEventFilter(this);
		connect(chip, &QPushButton::clicked, this, [this, classificationId = classification.id]() { removeClassification(classificationId); }, Qt::QueuedConnection);
		m_classificationFlowLayout->addWidget(chip);
	}

	m_ui->classClassificationWidget->setVisible(m_classificationFlowLayout->count() > 0);
	m_classificationFlowLayout->invalidate();
	m_ui->classClassificationWidget->updateGeometry();
	m_ui->verticalLayout_2->invalidate();
	m_ui->formLayout_3->invalidate();
	m_ui->formLayout_3->activate();
	setUpdatesEnabled(true);
	update();
}

void TwitchLiveInfoWidget::updateTagCharacterCount()
{
	if (pls_is_app_exiting())
		return;
	const QString text = m_ui->tagSearch->text();
	int count = graphemeLength(text);
	const bool truncated = count > kMaximumTagLength;
	if (truncated) {
		const QString limited = leftGraphemes(text, kMaximumTagLength);
		{
			const QSignalBlocker blocker(m_ui->tagSearch);
			m_ui->tagSearch->setText(limited);
			m_ui->tagSearch->setCursorPosition(limited.size());
		}
		count = kMaximumTagLength;
	}
	m_ui->tagCountLabel->setText(moduleText("Twitch.LiveInfo.Count", "%1/%2").arg(count).arg(kMaximumTagLength));
	if (truncated)
		TwitchErrorPresenter::show(window(), QStringLiteral("Twitch.LiveInfo.TagInvalid"),
					   QStringLiteral("Tags can contain up to 25 characters and cannot contain spaces or special characters."));
}

void TwitchLiveInfoWidget::reportFatalError(const TwitchApiError &apiError)
{
	bool isExpired = isTwitchTokenExpiredError(apiError);
	setBusy(false);
	const QString code = errorCode(apiError, QStringLiteral("load"));
	const QString message = moduleText(code, moduleText("Twitch.Error.Load", "Unable to load Twitch live information."));
	emit liveInfoOperationFinished(false, message, isExpired);
}

void TwitchLiveInfoWidget::reportSaveError(const TwitchApiError &apiError)
{
	bool isExpired = isTwitchTokenExpiredError(apiError);

	setBusy(false);
	const auto code = errorCode(apiError, QStringLiteral("save"));
	const QString message = moduleText(code, moduleText("Twitch.Error.Save", "Unable to save Twitch live information."));
	emit liveInfoOperationFinished(false, message, isExpired);
}

QString TwitchLiveInfoWidget::errorCode(const TwitchApiError &apiError, const QString &operation) const
{
	return twitchErrorCode(apiError, operation);
}

bool TwitchLiveInfoWidget::liveInfoEquals(const TwitchLiveInfoState &left, const TwitchLiveInfoState &right)
{
	return left.title == right.title && left.category.id == right.category.id && left.category.name == right.category.name && left.category.boxArtUrl == right.category.boxArtUrl &&
	       left.broadcasterLanguage == right.broadcasterLanguage && left.tags == right.tags && left.contentClassificationLabelIds == right.contentClassificationLabelIds &&
	       left.brandedContent == right.brandedContent;
}
