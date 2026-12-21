/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "ChannelsEmptyStatePanel.h"
#include "PlatformLocale.h"
#include "ui_ChannelsEmptyStatePanel.h"
#include <algorithm>
#include <QGraphicsOpacityEffect>
#include <QFontMetrics>
#include <QIcon>
#include <QPixmap>
#include <QResizeEvent>
#include <QStyle>
#include <obs-module.h>
#include <EventBus.h>
#include <libprism.h>
#include <liblog.h>
#include <libutils-api.h>

namespace {
// Native :hover/:pressed QSS pseudo-states don't reliably re-apply qproperty-* declarations
// (e.g. qproperty-iconSize) in Qt's style sheet engine. Track the state via a plain widget
// property and force an explicit re-polish instead.
void setButtonState(QWidget *widget, const QString &state)
{
	widget->setProperty("state", state);
	widget->style()->unpolish(widget);
	widget->style()->polish(widget);
}

const QString &plusIconObjectName()
{
	static const QString name = QStringLiteral("ChannelTypeButtonPlusIcon");
	return name;
}

constexpr int kPlusIconSize = 16;

const QLatin1String &cardNormalState()
{
	static const QLatin1String state("normal");
	return state;
}

const QLatin1String &cardHoverState()
{
	static const QLatin1String state("hover");
	return state;
}

const QLatin1String &cardPressedState()
{
	static const QLatin1String state("pressed");
	return state;
}

bool isActiveCardState(const QString &state)
{
	return state == cardHoverState() || state == cardPressedState();
}

template<typename T> T *findDirectChild(const QObject *parent, const QString &objectName)
{
	return parent->findChild<T *>(objectName, Qt::FindDirectChildrenOnly);
}

// The card state tint and "+" hint are real child widgets, not a CSS border-image: Qt's style
// sheet engine paints border-image opaquely over the button's own icon/text (confirmed by
// visual testing - it hid the channel icon and name entirely instead of letting them show
// through a translucent tint). A child widget always paints on top of its parent via Qt's
// normal widget z-order, so this composites correctly regardless of stylesheet layering,
// while the translucent tint remains an independent layer over the complete card.
const QString &cardStateOverlayObjectName()
{
	static const QString name = QStringLiteral("ChannelTypeButtonStateOverlay");
	return name;
}

QFrame *cardStateOverlay(const QToolButton *button)
{
	return findDirectChild<QFrame>(button, cardStateOverlayObjectName());
}

void positionCardStateOverlay(QToolButton *button)
{
	if (auto *overlay = cardStateOverlay(button))
		overlay->setGeometry(0, 0, button->width(), button->height());
}

QLabel *plusOverlay(const QToolButton *button)
{
	return findDirectChild<QLabel>(button, plusIconObjectName());
}

void positionPlusOverlay(QToolButton *button)
{
	if (auto *overlay = plusOverlay(button))
		overlay->move((button->width() - overlay->width()) / 2, (button->height() - overlay->height()) / 2);
}

void setCardButtonState(QToolButton *button, const QString &state, int targetColWidth = 0)
{
	if (targetColWidth > 0)
		button->setFixedWidth(targetColWidth);
	if (auto *overlay = cardStateOverlay(button)) {
		setButtonState(overlay, state);
		overlay->setVisible(isActiveCardState(state));
	}
	if (auto *overlay = plusOverlay(button))
		overlay->setVisible(isActiveCardState(state));
}

QString modulePath(const QString &relative)
{
	const QByteArray bytes = relative.toUtf8();
	char *raw = obs_module_file(bytes.constData());
	const QString result = raw ? QString::fromUtf8(raw) : QString{};
	if (raw)
		bfree(raw);
	return result;
}

} // namespace

ChannelsEmptyStatePanel::ChannelsEmptyStatePanel(QWidget *parent) : QFrame(parent)
{
	setObjectName(QStringLiteral("ChannelsEmptyStatePanel"));
	setMinimumSize(0, 0);
	setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
}

void ChannelsEmptyStatePanel::buildUi()
{
	ui = std::make_unique<Ui::ChannelsEmptyStatePanel>();
	ui->setupUi(this);
	setProperty("systemTheme", pls_is_system_theme());
	// All themes use the Light theme's black "+" over the bright hover/pressed tint.
	// Load it once for this panel and reuse it across cards and theme refreshes.
	if (!m_plusIconPixmap.load(modulePath(QStringLiteral("resources/images/Light/channels/ic-channel-card-plus.svg"))))
		PLS_WARN("ChannelsEmptyStatePanel", "failed to load channel card plus icon");
	ui->verticalLayout->setStretchFactor(ui->GridScrollArea, 100);
	ui->verticalLayout->setStretch(ui->verticalLayout->count() - 1, 1);
	ui->GridScrollArea->setMinimumSize(0, 0);
	ui->GridScrollArea->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Ignored);
	ui->verticalLayout->setAlignment(ui->TitleLabel, Qt::AlignHCenter);
	// Do NOT pin the NoteLabel horizontally: a Qt::AlignHCenter here would freeze its width to
	// sizeHint().width(), which does not follow the panel, so the word-wrapped text would stay
	// stuck at a fixed line count no matter how wide the dock grows. Let it stretch to the full
	// panel width - the text stays visually centered via its own AlignCenter alignment, while
	// heightForWidth() then yields 2 lines on a narrow dock (fully visible, no clipping) and
	// collapses to 1 line as the dock widens.
	const QSize iconSize(115, 40);
	ui->AddCustomChannelBtn->setIconSize(iconSize);
	ui->AddCustomChannelBtn->setIcon(QIcon{});
	ui->AddCustomChannelBtn->setAccessibleName(platformTr("Channels.AddRTMP"));
	ui->TitleLabel->setText(platformTr("Channels.emptystate.Title"));
	ui->NoteLabel->setText(platformTr("Channels.emptystate.Note"));
	ui->NoteLabel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
	ui->NoteLabel->setMinimumHeight(0);
	ui->AddCustomChannelBtn->setText(platformTr("Channels.AddRTMP"));
	ui->AddCustomChannelBtn->setToolTip(platformTr("Channels.AddRTMP"));
	auto *stateOverlay = new QFrame(ui->AddCustomChannelBtn);
	stateOverlay->setObjectName(cardStateOverlayObjectName());
	stateOverlay->setAttribute(Qt::WA_TransparentForMouseEvents);
	auto *stateOverlayOpacity = new QGraphicsOpacityEffect(stateOverlay);
	stateOverlayOpacity->setOpacity(0.8);
	stateOverlay->setGraphicsEffect(stateOverlayOpacity);
	stateOverlay->hide();
	positionCardStateOverlay(ui->AddCustomChannelBtn);

	auto *plusIcon = new QLabel(ui->AddCustomChannelBtn);
	plusIcon->setObjectName(plusIconObjectName());
	plusIcon->setAttribute(Qt::WA_TransparentForMouseEvents);
	plusIcon->resize(kPlusIconSize, kPlusIconSize);
	plusIcon->setPixmap(m_plusIconPixmap);
	plusIcon->hide();
	positionPlusOverlay(ui->AddCustomChannelBtn);
	ui->AddCustomChannelBtn->installEventFilter(this);
	setCardButtonState(ui->AddCustomChannelBtn, cardNormalState());
	// The viewport is the dock's actual visible content area. Rebuild the existing grid
	// when it changes so card widths and the content container use the same width.
	ui->GridScrollArea->viewport()->installEventFilter(this);
	connect(ui->AddCustomChannelBtn, &QToolButton::clicked, this, [this]() {
		const auto found = std::find_if(m_platforms.cbegin(), m_platforms.cend(), [](const auto &platform) { return platform && platform->id() == pls::PlatformId::CustomRtmp; });
		if (found == m_platforms.cend()) {
			return;
		}
		emit customRtmpRequested(QJsonObject{});
	});

	connect(pls_event_bus(), &pls::EventBus::themeChanged, this, [this](const QString &, bool) { refreshThemeResources(); });
	m_uiBuilt = true;
}

ChannelsEmptyStatePanel::~ChannelsEmptyStatePanel() = default;

void ChannelsEmptyStatePanel::ensureUiBuilt()
{
	pls_check_app_exiting();
	if (m_uiBuilt && !m_platformsDirty)
		return;

	if (!m_uiBuilt)
		buildUi();
	if (m_platformsDirty) {
		m_platformsDirty = false;
		populateEntries();
	}
	const int noteHeight = ui->NoteLabel->heightForWidth(ui->NoteLabel->width());
	ui->NoteLabel->setFixedHeight(qMax(0, noteHeight));
	// Recalculate once the newly created widgets have their final styles and geometry.
	pls_async_call_mt(this, [this]() {
		pls_check_app_exiting();
		updateResponsiveColumns();
	});
}

void ChannelsEmptyStatePanel::refreshThemeResources()
{
	const bool systemTheme = pls_is_system_theme();
	if (property("systemTheme").toBool() != systemTheme) {
		setProperty("systemTheme", systemTheme);
		pls_flush_style_recursively(this);
	}

	auto &catalog = PlatformCatalog::instance();
	const auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
	auto customPlatform = pls_query_instance<pls::ILivePlatform>(pls::IID::LivePlatform, pls::PlatformId::CustomRtmp);
	QString keyName = customPlatform ? customPlatform->getEnumName() : QStringLiteral("CustomRtmp");
	ui->AddCustomChannelBtn->setIcon(catalog.addChannelCardIcon(keyName, customPlatform, theme));
	if (auto *overlay = plusOverlay(ui->AddCustomChannelBtn))
		overlay->setPixmap(m_plusIconPixmap);

	for (int index = 0; index < m_entries.size() && index < m_cardButtons.size(); ++index) {
		const auto &item = m_entries.at(index);
		m_cardButtons.at(index)->setIcon(catalog.addChannelCardIcon(item.key, item.platform, theme));
		if (auto *overlay = plusOverlay(m_cardButtons.at(index)))
			overlay->setPixmap(m_plusIconPixmap);
	}

	updateResponsiveColumns();
}

void ChannelsEmptyStatePanel::setPlatforms(const pls::ILivePlatforms &platforms)
{
	m_platforms = platforms;
	m_platformsDirty = true;
}

void ChannelsEmptyStatePanel::populateEntries()
{
	for (auto *button : std::as_const(m_cardButtons)) {
		ui->ItemGridLayout->removeWidget(button);
		button->deleteLater();
	}
	m_cardButtons.clear();
	m_currentColumns = 0;

	const bool hasCustomRtmp = std::any_of(m_platforms.cbegin(), m_platforms.cend(), [](const auto &platform) { return platform && platform->id() == pls::PlatformId::CustomRtmp; });
	ui->AddCustomChannelBtn->setVisible(hasCustomRtmp);

	auto &catalog = PlatformCatalog::instance();
	const auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
	auto customPlatform = pls_query_instance<pls::ILivePlatform>(pls::IID::LivePlatform, pls::PlatformId::CustomRtmp);
	QString keyName = customPlatform ? customPlatform->getEnumName() : QStringLiteral("CustomRtmp");
	ui->AddCustomChannelBtn->setIcon(catalog.addChannelCardIcon(keyName, customPlatform, theme));

	m_entries = catalog.resolveEntries(m_platforms);
	// Kick and Instagram are catalog entries routed through the same
	// Custom RTMP platform instance. Filter only the ordinary catalog key;
	// filtering by item.platform->id() would remove those preset entries too.
	m_entries.erase(std::remove_if(m_entries.begin(), m_entries.end(), [keyName](const auto &item) { return item.key.compare(keyName, Qt::CaseInsensitive) == 0; }), m_entries.end());
	m_cardButtons.reserve(m_entries.size());
	for (const auto &item : m_entries) {
		auto *button = new QToolButton(ui->GridContainer);
		button->setObjectName(QStringLiteral("ChannelTypeButton"));
		button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
		button->setText(item.connected ? platformTr("Channels.Linked") : item.name);
		button->setToolTip(item.name);
		button->setIcon(catalog.addChannelCardIcon(item.key, item.platform, theme));
		button->setIconSize(QSize(115, 40));
		button->setMinimumWidth(kMinCardWidth);
		button->setEnabled(!item.connected);

		auto *stateOverlay = new QFrame(button);
		stateOverlay->setObjectName(cardStateOverlayObjectName());
		stateOverlay->setAttribute(Qt::WA_TransparentForMouseEvents);
		auto *stateOverlayOpacity = new QGraphicsOpacityEffect(stateOverlay);
		stateOverlayOpacity->setOpacity(0.8);
		stateOverlay->setGraphicsEffect(stateOverlayOpacity);
		stateOverlay->hide();
		positionCardStateOverlay(button);

		auto *plusIcon = new QLabel(button);
		plusIcon->setObjectName(plusIconObjectName());
		plusIcon->setAttribute(Qt::WA_TransparentForMouseEvents);
		plusIcon->resize(kPlusIconSize, kPlusIconSize);
		plusIcon->setPixmap(m_plusIconPixmap);
		plusIcon->hide();
		positionPlusOverlay(button);

		setCardButtonState(button, cardNormalState(), kMinCardWidth);
		button->installEventFilter(this);
		connect(button, &QToolButton::clicked, this, [this, item]() {
			if (!item.platform) {
				return;
			}
			if (item.platform->id() == pls::PlatformId::CustomRtmp)
				emit customRtmpRequested(item.raw);
			else
				emit loginRequested(item.platform);
		});
		m_cardButtons.append(button);
	}

	updateResponsiveColumns();
}

void ChannelsEmptyStatePanel::showEvent(QShowEvent *event)
{
	QFrame::showEvent(event);
	if (!m_uiBuilt)
		return;
	updateResponsiveColumns();
}

void ChannelsEmptyStatePanel::resizeEvent(QResizeEvent *event)
{
	QFrame::resizeEvent(event);
	if (!m_uiBuilt)
		return;
	// Pin the NoteLabel to exactly the height its wrapped text needs at the current width,
	// recomputed on every resize. setFixedHeight overwrites the previous pinned value each
	// pass (unlike setMinimumHeight, whose one-way minimum then fed back into QLabel's
	// heightForWidth and froze the label at its first line count). So a narrow panel keeps
	// tall multi-line translations (e.g. Korean) fully visible - no clipping - while a
	// wider panel that fits a single line re-pins to one line and collapses.
	const int noteHeight = ui->NoteLabel->heightForWidth(ui->NoteLabel->width());
	ui->NoteLabel->setFixedHeight(qMax(0, noteHeight));
	updateResponsiveColumns();
}

bool ChannelsEmptyStatePanel::eventFilter(QObject *watched, QEvent *event)
{
	if (!m_uiBuilt)
		return QFrame::eventFilter(watched, event);
	if (watched == ui->GridScrollArea->viewport() && event->type() == QEvent::Resize) {
		auto *resizeEvent = static_cast<QResizeEvent *>(event);
		// Column fit depends only on width. During the initial System-theme layout,
		// height-only changes happen before the native scrollbar is released and must
		// not overwrite the full-width two-column candidate with the narrow viewport.
		if (resizeEvent->oldSize().width() != resizeEvent->size().width())
			updateResponsiveColumns();
	}

	auto *button = qobject_cast<QToolButton *>(watched);
	if (!button || (!m_cardButtons.contains(button) && button != ui->AddCustomChannelBtn))
		return QFrame::eventFilter(watched, event);

	if (event->type() == QEvent::Resize)
		positionCardStateOverlay(button);
	if (event->type() == QEvent::Resize)
		positionPlusOverlay(button);

	if (button->isEnabled()) {
		switch (event->type()) {
		case QEvent::Enter:
		case QEvent::MouseButtonRelease:
			setCardButtonState(button, cardHoverState(), m_currentTargetColWidth);
			break;
		case QEvent::Leave:
			setCardButtonState(button, cardNormalState(), m_currentTargetColWidth);
			break;
		case QEvent::MouseButtonPress:
			setCardButtonState(button, cardPressedState(), m_currentTargetColWidth);
			break;
		default:
			break;
		}
	}

	return QFrame::eventFilter(watched, event);
}

void ChannelsEmptyStatePanel::updateResponsiveColumns()
{
	if (!m_uiBuilt)
		return;
	if (m_entries.isEmpty() && ui->AddCustomChannelBtn->isHidden())
		return;

	// The viewport is the width in which cards must actually be laid out.
	const int available = ui->GridScrollArea->viewport()->width();
	int fitAvailable = available;
	// The native System-theme scrollbar reserves width before the grid has a chance to
	// collapse from four rows to two. Use the full scroll area only to decide the column
	// count; keep the container itself within the viewport so the right column is not
	// covered if the scrollbar remains visible.
	if (pls_is_system_theme())
		fitAvailable = qMax(fitAvailable, ui->GridScrollArea->width());
	if (available <= 0) {
		pls_async_call_mt(this, [this]() {
			pls_check_app_exiting();
			if (isVisible())
				updateResponsiveColumns();
		});
		return;
	}

	const int itemCount = m_cardButtons.size() + (!ui->AddCustomChannelBtn->isHidden() ? 1 : 0);
	const int maxColumns = itemCount;
	int columns = (fitAvailable + kCardGap) / (kMinCardWidth + kCardGap);
	columns = qBound(1, columns, maxColumns);

	if (columns != m_currentColumns || available != m_currentAvailableWidth) {
		m_currentColumns = columns;
		m_currentAvailableWidth = available;
		rebuildGrid(columns, available);
	}
}

void ChannelsEmptyStatePanel::rebuildGrid(int columns, int available)
{
	ui->GridContainer->setFixedWidth(available);

	for (auto *button : std::as_const(m_cardButtons))
		ui->ItemGridLayout->removeWidget(button);
	ui->ItemGridLayout->removeWidget(ui->AddCustomChannelBtn);

	for (int col = 0; col < ui->ItemGridLayout->columnCount(); ++col) {
		// A previous wider dock can leave a minimum width on columns that no longer
		// exist after the responsive layout reduces its column count.
		ui->ItemGridLayout->setColumnMinimumWidth(col, 0);
		ui->ItemGridLayout->setColumnStretch(col, 0);
	}
	for (int row = 0; row < ui->ItemGridLayout->rowCount(); ++row)
		ui->ItemGridLayout->setRowStretch(row, 0);

	ui->ItemGridLayout->setHorizontalSpacing(kCardGap);
	ui->ItemGridLayout->setVerticalSpacing(kCardGap);
	const QMargins margins = ui->ItemGridLayout->contentsMargins();
	ui->ItemGridLayout->setContentsMargins(0, margins.top(), 0, margins.bottom());

	const int perColumnShare = (available - (columns - 1) * kCardGap) / columns;
	// A System-theme scrollbar can temporarily make a two-column viewport narrower
	// than the normal minimum. Shrink both columns evenly until the scrollbar is
	// released instead of extending the right column underneath it.
	const bool shrinkForSystemScrollbar = columns > 1 && perColumnShare < kMinCardWidth && pls_is_system_theme();
	const int targetColWidth = shrinkForSystemScrollbar ? qMax(1, perColumnShare) : qBound(kMinCardWidth, perColumnShare, kMaxCardWidth);
	m_currentTargetColWidth = targetColWidth;
	const bool singleColumnWithTrailingStretch = columns == 1 && perColumnShare > kMaxCardWidth;
	const int columnSpan = singleColumnWithTrailingStretch ? 2 : 1;

	for (int index = 0; index < m_cardButtons.size(); ++index) {
		auto *button = m_cardButtons.at(index);
		button->setFixedWidth(targetColWidth);
		if (singleColumnWithTrailingStretch)
			ui->ItemGridLayout->addWidget(button, index / columns, 0, 1, columnSpan, Qt::AlignHCenter);
		else
			ui->ItemGridLayout->addWidget(button, index / columns, index % columns);
	}
	if (!ui->AddCustomChannelBtn->isHidden()) {
		const int addIndex = m_cardButtons.size();
		ui->AddCustomChannelBtn->setFixedWidth(targetColWidth);
		if (singleColumnWithTrailingStretch)
			ui->ItemGridLayout->addWidget(ui->AddCustomChannelBtn, addIndex / columns, 0, 1, columnSpan, Qt::AlignHCenter);
		else
			ui->ItemGridLayout->addWidget(ui->AddCustomChannelBtn, addIndex / columns, addIndex % columns);
	}

	if (perColumnShare > kMaxCardWidth) {
		for (int col = 0; col < columns; ++col) {
			ui->ItemGridLayout->setColumnMinimumWidth(col, kMaxCardWidth);
			ui->ItemGridLayout->setColumnStretch(col, 0);
		}
		ui->ItemGridLayout->setColumnStretch(columns, 1);
	} else {
		for (int col = 0; col < columns; ++col) {
			ui->ItemGridLayout->setColumnMinimumWidth(col, targetColWidth);
			ui->ItemGridLayout->setColumnStretch(col, 1);
		}
		ui->ItemGridLayout->setColumnStretch(columns, 0);
	}

	// Card height is fixed (min-height == max-height in CSS), so rows never need to
	// grow. QScrollArea::widgetResizable stretches GridContainer to at least the
	// viewport height, and with every row's stretch at 0 that leftover height would
	// otherwise still be split evenly across rows (Qt distributes surplus space
	// evenly among equal-stretch rows even when that shared stretch is 0). Adding a
	// trailing spacer row with stretch 1 soaks up the leftover instead, so rows stay
	// pinned to the card height and the vertical gap between rows stays fixed.
	const int itemCount = m_cardButtons.size() + (!ui->AddCustomChannelBtn->isHidden() ? 1 : 0);
	const int rows = (itemCount + columns - 1) / columns;
	ui->ItemGridLayout->setRowStretch(rows, 1);

	// QScrollArea::sizeHint() doesn't track its widget's actual content size, so an
	// Expanding size policy alone can't make GridScrollArea hug the grid's real
	// height - it either always grabs the full remaining dock height (pushing
	// AddCustomChannelBtn away from the cards) or, with a non-expanding policy,
	// collapses to an unrelated, too-small default (clipping most of the rows).
	// Cap its maximum height at the grid's true content height instead: it still
	// shrinks and shows a scrollbar when the dock is too short, but never grows
	// past what the current rows need, so any real leftover space is pushed onto the
	// trailing spacer below the scrollable content. Ask ItemGridLayout for
	// that height directly (rather than re-deriving rows * card height + spacing by
	// hand) so it always matches what the layout actually computes - the trailing
	// absorber row contributes 0 to sizeHint() since stretch only governs how
	// leftover space beyond the hint is distributed, not the hint itself.
	//
	// Measuring right here, synchronously, can still undershoot: the buttons were
	// just created/reparented into ItemGridLayout in this same call, and Qt hasn't
	// necessarily resolved their style-sheet-driven min/max-height yet, so
	// sizeHint() can report a smaller, not-yet-styled size. Defer the actual
	// measurement to the next event loop iteration, by which point layout/style has
	// settled, so the cap reflects the real rendered card height.
	pls_async_call_mt(this, [this]() {
		pls_check_app_exiting();
		ui->GridScrollArea->setMaximumHeight(ui->ItemGridLayout->sizeHint().height());
		ui->GridScrollArea->updateGeometry();
	});
}
