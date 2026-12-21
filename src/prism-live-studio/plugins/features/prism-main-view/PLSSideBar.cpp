/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSSideBar.h"

#include <algorithm>

#include <qmainwindow.h>
#include <qmenubar.h>
#include <qtoolbar.h>
#include <qstatusbar.h>
#include <qevent.h>
#include <qframe.h>
#include <qpointer.h>
#include <qscrollarea.h>
#include <qtoolbutton.h>
#include <qtooltip.h>
#include <qwidget.h>

#include <InstanceManager.h>
#include <libprism.h>

namespace {
constexpr int kSideBarSeparatorWidth = 24;
constexpr int kSideBarPrimarySeparatorHeight = 2;
constexpr int kSideBarSeparatorHeight = 1;
constexpr int kSideBarButtonSpacing = 8;
constexpr int kSideBarSeparatorVerticalPadding = 2;

bool isSideBarSeparatorIndex(pls::SideBarButtonIndex index)
{
	return index == pls::SideBarButtonIndex::Separator1 || index == pls::SideBarButtonIndex::Separator2 || index == pls::SideBarButtonIndex::Separator3 ||
	       index == pls::SideBarButtonIndex::Separator4;
}

bool hasSideBarSeparatorBetween(pls::SideBarButtonIndex left, pls::SideBarButtonIndex right)
{
	const auto isBetween = [left, right](pls::SideBarButtonIndex separator) { return left < separator && separator < right; };

	return isBetween(pls::SideBarButtonIndex::Separator1) || isBetween(pls::SideBarButtonIndex::Separator2) || isBetween(pls::SideBarButtonIndex::Separator3) ||
	       isBetween(pls::SideBarButtonIndex::Separator4);
}

void appendButtonStyleSheet(QString &styleSheet, const pls::ISideBarButtonPtr &button)
{
	if (!button)
		return;
	const QString objectName = button->objectName();
	if (objectName.isEmpty())
		return;

	QString buttonStyleSheet = button->styleSheet();
	if (buttonStyleSheet.isEmpty())
		return;

	buttonStyleSheet.replace(QStringLiteral("QToolButton"), QStringLiteral("QToolButton#%1").arg(objectName));
	styleSheet += buttonStyleSheet;
}
}

static QPointer<PLSSideBar> s_sideBar = nullptr;

PLSSideBar::PLSSideBar(QWidget *parent) : QFrame(parent)
{
	s_sideBar = this;
	pls_use_css(this, QStringLiteral("PLSSideBar"));
	connect(pls_event_bus(), &pls::EventBus::themeChanged, this, [this]() { refreshThemeStyles(); });
}

PLSSideBar *PLSSideBar::instance()
{
	return s_sideBar;
}

void PLSSideBar::init(QMainWindow *mainWindow, QToolBar *sideBarToolBar)
{
	m_mainWindow = mainWindow;
	m_menuBar = mainWindow->menuBar();
	m_sideBarToolBar = sideBarToolBar;
	m_statusBar = m_mainWindow->statusBar();

	m_mainWindow->installEventFilter(this);
	m_menuBar->installEventFilter(this);
	m_sideBarToolBar->installEventFilter(this);
	m_statusBar->installEventFilter(this);

	raise();
}

void PLSSideBar::loadButtons()
{
	auto mainLayout = new QVBoxLayout(this);
	mainLayout->setContentsMargins(0, 0, 0, 18);
	mainLayout->setSpacing(0);

	auto scrollArea = new QScrollArea(this);
	scrollArea->setObjectName(QStringLiteral("sideBarScrollArea"));
	scrollArea->setFrameShape(QFrame::NoFrame);
	scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
	scrollArea->setWidgetResizable(true);

	auto scrollContent = new QWidget(scrollArea);
	scrollContent->setObjectName(QStringLiteral("sideBarScrollContent"));
	m_scrollContent = scrollContent;
	scrollContent->setStyleSheet(buildButtonStyleSheet());
	scrollArea->setWidget(scrollContent);

	auto layout = new QVBoxLayout(scrollContent);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(kSideBarButtonSpacing);
	auto topButtons = pls_query_instances<pls::ISideBarButton>(pls::IID::SideBarButton, pls::SideBarButtonPosition::Top);
	addButtons(layout, topButtons);
	// Keep a real, transparent widget at the top of the flexible gap so overlay
	// geometry can use the same native and Qt coordinate helpers as buttons.
	auto bottomButtonsAnchor = new QWidget(scrollContent);
	bottomButtonsAnchor->setObjectName(QStringLiteral("sideBarBottomButtonsAnchor"));
	bottomButtonsAnchor->setAttribute(Qt::WA_TransparentForMouseEvents);
	bottomButtonsAnchor->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
	layout->addWidget(bottomButtonsAnchor, 0);
	m_bottomButtonsAnchor = bottomButtonsAnchor;
	auto bottomButtons = pls_query_instances<pls::ISideBarButton>(pls::IID::SideBarButton, pls::SideBarButtonPosition::Bottom);
	addButtons(layout, bottomButtons);

	mainLayout->addWidget(scrollArea);
}

pls::ISideBarButtonPtr PLSSideBar::button(pls::SideBarButtonIndex index) const
{
	auto iter = std::find_if(m_buttons.begin(), m_buttons.end(), [index](const auto &i) { return index == i.first->index(); });
	if (iter != m_buttons.end())
		return iter->first;
	return nullptr;
}

QWidget *PLSSideBar::widget(pls::SideBarButtonIndex index) const
{
	auto iter = std::find_if(m_buttons.begin(), m_buttons.end(), [index](const auto &i) { return index == i.first->index(); });
	if (iter != m_buttons.end())
		return iter->second;
	return nullptr;
}

QWidget *PLSSideBar::bottomButtonsAnchor() const
{
	return m_bottomButtonsAnchor;
}

bool PLSSideBar::getButton(QPair<pls::ISideBarToolButtonPtr, QWidget *> &toolButton, pls::SideBarButtonIndex index) const
{
	auto iter = std::find_if(m_buttons.begin(), m_buttons.end(), [index](const auto &i) { return index == i.first->index(); });
	if (iter == m_buttons.end())
		return false;
	else if (iter->first->type() != pls::ISideBarButton::Type::ToolButton)
		return false;
	toolButton = {pls_dynamic_cast<pls::ISideBarToolButton>(iter->first), iter->second};
	return true;
}

bool PLSSideBar::getButton(QPair<pls::ISideBarCustomButtonPtr, QWidget *> &toolButton, pls::SideBarButtonIndex index) const
{
	auto iter = std::find_if(m_buttons.begin(), m_buttons.end(), [index](const auto &i) { return index == i.first->index(); });
	if (iter == m_buttons.end())
		return false;
	else if (iter->first->type() != pls::ISideBarButton::Type::CustomButton)
		return false;
	toolButton = {pls_dynamic_cast<pls::ISideBarCustomButton>(iter->first), iter->second};
	return true;
}

bool PLSSideBar::isChecked(pls::SideBarButtonIndex index) const
{
	if (QPair<pls::ISideBarToolButtonPtr, QWidget *> button; !getButton(button, index))
		return false;
	else if (button.first->isCheckable())
		return static_cast<QToolButton *>(button.second)->isChecked();
	return false;
}

void PLSSideBar::setChecked(pls::SideBarButtonIndex index, bool checked)
{
	if (QPair<pls::ISideBarToolButtonPtr, QWidget *> button; getButton(button, index)) {
		auto toolButton = static_cast<QToolButton *>(button.second);
		toolButton->setIcon(button.first->icon(checked));
		QSignalBlocker blocker(toolButton);
		toolButton->setChecked(checked);
		pls_flush_style(toolButton);
	}
}

void PLSSideBar::updateIcon(pls::SideBarButtonIndex index)
{
	if (QPair<pls::ISideBarToolButtonPtr, QWidget *> button; getButton(button, index)) {
		auto toolButton = static_cast<QToolButton *>(button.second);
		toolButton->setIcon(button.first->icon(toolButton->isChecked()));
	}
}

void PLSSideBar::addButtons(QVBoxLayout *layout, const pls::ISideBarButtons &buttons)
{
	auto sortedButtons = buttons;
	std::stable_sort(sortedButtons.begin(), sortedButtons.end(), [](const auto &left, const auto &right) { return left->index() < right->index(); });

	bool hasPreviousIndex = false;
	auto previousIndex = pls::SideBarButtonIndex::UserInfo;
	for (auto button : sortedButtons) {
		if (hasPreviousIndex && hasSideBarSeparatorBetween(previousIndex, button->index()))
			addSeparator(layout, previousIndex < pls::SideBarButtonIndex::Separator1 && pls::SideBarButtonIndex::Separator1 < button->index() ? kSideBarPrimarySeparatorHeight
																			  : kSideBarSeparatorHeight);

		if (isSideBarSeparatorIndex(button->index())) {
			addSeparator(layout, button->index() == pls::SideBarButtonIndex::Separator1 ? kSideBarPrimarySeparatorHeight : kSideBarSeparatorHeight);
			previousIndex = button->index();
			hasPreviousIndex = true;
			continue;
		}

		switch (button->type()) {
		case pls::ISideBarButton::Type::ToolButton:
			if (auto toolButton = pls_dynamic_cast<pls::ISideBarToolButton>(button))
				addToolButton(layout, toolButton);
			break;
		case pls::ISideBarButton::Type::CustomButton:
			if (auto customButton = pls_dynamic_cast<pls::ISideBarCustomButton>(button))
				addCustomButton(layout, customButton);
			break;
		}

		previousIndex = button->index();
		hasPreviousIndex = true;
	}
}

void PLSSideBar::addToolButton(QVBoxLayout *layout, pls::ISideBarToolButtonPtr button)
{
	auto toolButton = new QToolButton();
	toolButton->setToolTip(button->tooltip());
	toolButton->setAttribute(Qt::WA_AlwaysShowToolTips);
	toolButton->installEventFilter(this);
	toolButton->setCursor(Qt::PointingHandCursor);
	toolButton->setToolButtonStyle(Qt::ToolButtonIconOnly);
	toolButton->setIcon(button->icon(button->isChecked()));
	toolButton->setIconSize(button->iconSize());
	toolButton->setFixedSize(button->iconSize());
	toolButton->setCheckable(button->isCheckable());
	toolButton->setChecked(button->isChecked());
	toolButton->setEnabled(button->isEnabled());
	toolButton->setObjectName(button->objectName());
	layout->addWidget(toolButton, 0, Qt::AlignHCenter);

	m_buttons.append({button, toolButton});

	connect(toolButton, &QToolButton::clicked, this, [this, button, toolButton](bool checked) {
		toolButton->setIcon(button->icon(checked));
		pls_flush_style(toolButton);
		for (const auto &[first, _] : m_buttons)
			first->onClicked(button.get(), checked);
		button->onClicked(checked);
	});
}

void PLSSideBar::addCustomButton(QVBoxLayout *layout, pls::ISideBarCustomButtonPtr button)
{
	auto customButton = button->button();
	if (customButton)
		layout->addWidget(customButton, 0, Qt::AlignHCenter);
}

void PLSSideBar::addSeparator(QVBoxLayout *layout, int height)
{
	auto separator = new QWidget(this);
	separator->setObjectName(QStringLiteral("sideBarSeparator"));
	// The layout spacing stays at 8px for buttons; the transparent padding makes the visible line 10px from buttons.
	separator->setFixedSize(kSideBarSeparatorWidth, height + kSideBarSeparatorVerticalPadding * 2);

	auto line = new QWidget(separator);
	line->setObjectName(QStringLiteral("sideBarSeparatorLine"));
	line->setGeometry(0, kSideBarSeparatorVerticalPadding, kSideBarSeparatorWidth, height);
	line->setStyleSheet(pls_theme_resource_dir() == QStringLiteral("Light") ? QStringLiteral("background-color: #0A0A0A; border-radius: 16px;") : QStringLiteral("background-color: #666666;"));
	m_separators.append(line);

	layout->addWidget(separator, 0, Qt::AlignHCenter);
}

QString PLSSideBar::buildButtonStyleSheet() const
{
	QString styleSheet;

	for (const auto &button : pls_query_instances<pls::ISideBarButton>(pls::IID::SideBarButton))
		appendButtonStyleSheet(styleSheet, button);
	return styleSheet;
}

void PLSSideBar::refreshThemeStyles()
{
	if (m_scrollContent)
		m_scrollContent->setStyleSheet(buildButtonStyleSheet());

	const bool light = pls_theme_resource_dir() == QStringLiteral("Light");
	for (const auto &separator : m_separators) {
		if (separator)
			separator->setStyleSheet(light ? QStringLiteral("background-color: #0A0A0A; border-radius: 16px;") : QStringLiteral("background-color: #666666;"));
	}
}

bool PLSSideBar::eventFilter(QObject *watched, QEvent *event)
{
	if (((m_mainWindow == watched) || (m_menuBar == watched) || (m_sideBarToolBar == watched) || (m_statusBar == watched)) && (event->type() == QEvent::Move || event->type() == QEvent::Resize)) {
		setGeometry(QRect(m_sideBarToolBar->mapTo(m_mainWindow, QPoint(0, 0)),
				  QPoint(m_sideBarToolBar->mapTo(m_mainWindow, QPoint(m_sideBarToolBar->width(), 0)).x(), m_statusBar->mapTo(m_mainWindow, QPoint(0, 0)).y())));
	}
	return false;
}

SideBarImpl::SideBarImpl(PLSSideBar *sideBar) : m_sideBar(sideBar) {}

pls::ISideBarButtonPtr SideBarImpl::button(pls::SideBarButtonIndex index) const
{
	if (m_sideBar)
		return m_sideBar->button(index);
	return nullptr;
}

QWidget *SideBarImpl::widget(pls::SideBarButtonIndex index) const
{
	if (m_sideBar)
		return m_sideBar->widget(index);
	return nullptr;
}

bool SideBarImpl::isChecked(pls::SideBarButtonIndex index)
{
	if (m_sideBar)
		return m_sideBar->isChecked(index);
	return false;
}

void SideBarImpl::setChecked(pls::SideBarButtonIndex index, bool checked)
{
	if (m_sideBar)
		m_sideBar->setChecked(index, checked);
}

void SideBarImpl::updateIcon(pls::SideBarButtonIndex index)
{
	if (m_sideBar)
		m_sideBar->updateIcon(index);
}

void SideBarImpl::setStyleSheet(pls::SideBarButtonIndex index, const QString &styleSheet)
{
	if (auto widget = this->widget(index); widget)
		widget->setStyleSheet(styleSheet);
}
