/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <EventBus.h>
#include <libprism.h>
#include <ISideBar.h>
#include <InstanceManager.h>
#include <IPrismInfo.h>

#include "PLSOpenSourceView.h"
#include "PLSProgramInfoDialog.h"
#include "PLSPrismInfoResources.h"

#include <qaction.h>
#include <qbytearray.h>
#include <QCoreApplication>
#include <qcursor.h>
#include <qdesktopservices.h>
#include <qevent.h>
#include <QHBoxLayout>
#include <qicon.h>
#include <qlabel.h>
#include <qmenu.h>
#include <qmessagebox.h>
#include <QMouseEvent>
#include <QKeySequence>
#include <qpixmap.h>
#include <QPointer>
#include <qsize.h>
#include <qstyle.h>
#include <qurl.h>
#include <qvariant.h>
#include <qwidget.h>
#include <qwidgetaction.h>

Q_DECLARE_METATYPE(QPointer<QAction>)

namespace {
constexpr const char *PendingPrismInfoActionProperty = "pendingPrismInfoAction";

QString trText(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

QString prismInfoLocaleName()
{
	const char *locale = obs_get_locale();
	if (!locale || !*locale)
		return QStringLiteral("en_US");
	return QString::fromUtf8(locale).replace(QChar('-'), QChar('_'));
}

QString prismInfoSupportLanguage()
{
	const QString language = prismInfoLocaleName();
	if (language == QStringLiteral("ko_KR") || language == QStringLiteral("id_ID"))
		return language.toLower();
	return QStringLiteral("en_us");
}

QString prismInfoWebsiteUrl()
{
	const QString language = prismInfoLocaleName();
	return language == QStringLiteral("ko_KR") ? QStringLiteral("https://prismlive.com/ko_kr/") : QStringLiteral("https://prismlive.com/en_us/");
}

void openPrismInfoUrl(const QString &url, const QString &title)
{
	if (!QDesktopServices::openUrl(QUrl(url, QUrl::TolerantMode)))
		QMessageBox::information(nullptr, QStringLiteral("PRISM Info"), title);
}

void showProgramInfoDialog()
{
	auto *parent = static_cast<QWidget *>(obs_frontend_get_main_window());
	auto *dialog = new PLSProgramInfoDialog(parent);
	dialog->setAttribute(Qt::WA_DeleteOnClose);
	dialog->open();
}

void showOpenSourceLicenseDialog()
{
	auto *parent = static_cast<QWidget *>(obs_frontend_get_main_window());
	auto *dialog = new PLSOpenSourceView(parent);
	dialog->setAttribute(Qt::WA_DeleteOnClose);
	dialog->open();
}

void hideObsHelpMenuAction(QWidget *mainWindow, const char *actionName)
{
	if (auto *action = mainWindow->findChild<QAction *>(QString::fromLatin1(actionName)))
		action->setVisible(false);
}

void hideObsHelpMenuActions()
{
	auto *mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	if (!mainWindow)
		return;

	if (auto *helpMenu = mainWindow->findChild<QMenu *>(QStringLiteral("menuBasic_MainMenu_Help")))
		helpMenu->menuAction()->setText(trText("Basic.MainMenu.Help.OBS"));

	hideObsHelpMenuAction(mainWindow, "actionDiscord");
	hideObsHelpMenuAction(mainWindow, "actionRepair");
	hideObsHelpMenuAction(mainWindow, "actionCheckForUpdates");
}


void onFrontendEvent(enum obs_frontend_event event, void *)
{
	if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING) {
		hideObsHelpMenuActions();
	}
}

class ProgramInfoActionWidget : public QWidget {
public:
	ProgramInfoActionWidget(QAction *action, const QString &title, const QString &iconPath, QWidget *parent = nullptr) : QWidget(parent), m_action(action)
	{
		setFixedHeight(28);
		setMinimumWidth(212);
		setObjectName(QStringLiteral("programInfoActionWidget"));
		setAttribute(Qt::WA_StyledBackground, true);
		setCursor(QCursor(Qt::PointingHandCursor));

		auto *layout = new QHBoxLayout(this);
		constexpr int padding = 12;
		layout->setContentsMargins(padding, 0, 20, 0);
		layout->setSpacing(0);

		auto *iconLabel = new QLabel(this);
		iconLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
		iconLabel->setFixedSize(18, 18);
		iconLabel->setScaledContents(true);
		iconLabel->setAlignment(Qt::AlignCenter);
		iconLabel->setPixmap(QIcon(iconPath).pixmap(18, 18));

		auto *titleLabel = new QLabel(title, this);
		titleLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
		titleLabel->setObjectName(QStringLiteral("programInfoTitleLabel"));

		layout->addWidget(iconLabel);
		layout->addSpacing(12);
		layout->addWidget(titleLabel);
		layout->addStretch();
	}

	// Reflect the row's selected state when navigation (keyboard or mouse)
	// makes its QAction current, so keyboard traversal shows the same highlight
	// as mouse hover.
	void setMenuSource(QMenu *menu)
	{
		if (!menu)
			return;
		QObject::connect(menu, &QMenu::hovered, this, [this](QAction *act) { setKeyboardSelected(act == m_action); });
	}

	void setKeyboardSelected(bool selected)
	{
		setInteractionState(selected ? QStringLiteral("hover") : QStringLiteral("normal"));
		update();
	}

protected:
	void enterEvent(QEnterEvent *event) override
	{
		m_hovered = true;
		setInteractionState(QStringLiteral("hover"));
		if (auto *menu = qobject_cast<QMenu *>(window()))
			menu->setActiveAction(m_action);
		update();
		QWidget::enterEvent(event);
	}

	void leaveEvent(QEvent *event) override
	{
		m_hovered = false;
		m_pressed = false;
		setInteractionState(QStringLiteral("normal"));
		if (auto *menu = qobject_cast<QMenu *>(window()); menu && menu->activeAction() == m_action)
			menu->setActiveAction(nullptr);
		update();
		QWidget::leaveEvent(event);
	}

	void mousePressEvent(QMouseEvent *event) override
	{
		if (event->button() == Qt::LeftButton) {
			m_pressed = true;
			setInteractionState(QStringLiteral("pressed"));
			update();
		}
		QWidget::mousePressEvent(event);
	}

	void mouseReleaseEvent(QMouseEvent *event) override
	{
		const bool shouldTrigger = m_pressed && event->button() == Qt::LeftButton && rect().contains(event->position().toPoint());
		m_pressed = false;
		setInteractionState(m_hovered ? QStringLiteral("hover") : QStringLiteral("normal"));
		update();
		if (shouldTrigger) {
			if (auto *menu = qobject_cast<QMenu *>(window()))
				menu->hide();
			if (m_action)
				m_action->trigger();
		}
		QWidget::mouseReleaseEvent(event);
	}

private:
	void setInteractionState(const QString &state)
	{
		setProperty("interactionState", state);
		if (auto *currentStyle = style()) {
			currentStyle->unpolish(this);
			currentStyle->polish(this);
		}
		update();
	}

	QAction *m_action = nullptr;
	bool m_hovered = false;
	bool m_pressed = false;
};
}

// Keyboard navigation for QMenu#helpMenu.
//
// This menu mixes regular QAction items with QWidgetAction embedded rows, which
// lets Qt route Tab/Shift+Tab into the embedded widgets' focus chain instead of
// selecting the regular QAction items, so tabbing skips those entries. Forward
// Tab/Backtab to the menu's own Up/Down selection path so Tab visits every item
// in order. The filter is scoped to the menu (and its embedded rows) and lives
// only for the duration of menu.exec(), so it never outlives the menu.
class PrismInfoMenuKeyFilter : public QObject {
public:
	explicit PrismInfoMenuKeyFilter(QMenu *menu, QObject *parent = nullptr) : QObject(parent), m_menu(menu) { watch(menu); }

	~PrismInfoMenuKeyFilter() override
	{
		// QObject does not auto-detach an event filter from the objects it
		// filters; if the watched objects outlive this filter (e.g. this stack
		// filter dies at the end of operator(), then the menu closes), their
		// eventFilters list would hold a dangling pointer. Unregister from every
		// still-alive watched object on the way out.
		for (const auto &watched : m_watched)
			if (watched)
				watched->removeEventFilter(this);
	}

	void watch(QObject *watched)
	{
		watched->installEventFilter(this);
		m_watched.append(watched);
	}

	bool eventFilter(QObject *watched, QEvent *event) override
	{
		if (event->type() == QEvent::KeyPress) {
			auto *keyEvent = static_cast<QKeyEvent *>(event);
			if (keyEvent->key() == Qt::Key_Tab || keyEvent->key() == Qt::Key_Backtab) {
				const bool forward = keyEvent->key() == Qt::Key_Tab;
				// NoModifier so the synthetic Up/Down is never misinterpreted as
				// a modified navigation (e.g. Shift+Tab -> Key_Up without Shift).
				QKeyEvent synthetic(QEvent::KeyPress, forward ? Qt::Key_Down : Qt::Key_Up, Qt::NoModifier);
				QCoreApplication::sendEvent(m_menu, &synthetic);
				return true; // consume Tab so the widget focus chain cannot steal it
			}
		}
		return QObject::eventFilter(watched, event);
	}

private:
	QMenu *m_menu = nullptr;
	QList<QPointer<QObject>> m_watched;
};

class PRISMInfo : public pls::ISideBarToolButton {
public:
	pls::SideBarButtonPosition position() const override { return pls::SideBarButtonPosition::Bottom; }
	pls::SideBarButtonIndex index() const override { return pls::SideBarButtonIndex::PRISMInfo; }
	QString name() const override { return QStringLiteral("PRISM Info"); }
	QString objectName() const override { return QStringLiteral("prismInfoSideBarBtn"); }
	QString styleSheet() const override
	{
		return pls_theme_button_style_sheet(QStringLiteral("prism-info"), QStringLiteral("sidebar/prism-info/ic_help_off_normal.svg"),
						    QStringLiteral("sidebar/prism-info/ic_help_off_over.svg"), QStringLiteral("sidebar/prism-info/ic_help_off_click.svg"),
						    QStringLiteral("sidebar/prism-info/ic_help_off_disable.svg"), QStringLiteral("sidebar/prism-info/ic_help_on_normal.svg"),
						    QStringLiteral("sidebar/prism-info/ic_help_on_normal.svg"), QStringLiteral("sidebar/prism-info/ic_help_on_normal.svg"),
						    QStringLiteral("sidebar/prism-info/ic_help_on_disable.svg"));
	}
	bool isCheckable() const override { return true; }
	QString tooltip() const override { return trText("RightArea.Help.Tooltip"); }
	void onClicked(bool checked) const override
	{
		auto sideBar = pls_query_instance<pls::ISideBar>(pls::IID::SideBar);
		if (!sideBar)
			return;

		QMenu menu;
		menu.setObjectName(QStringLiteral("helpMenu"));
		pls_use_css(&menu, QStringLiteral("PLSPrismInfo"));

		QList<QPair<pls::PrismInfoMenuItemId, QAction *>> items;
		for (auto i : pls_query_instances<pls::IPrismInfoMenuItems>(pls::IID::PrismInfoMenuItems))
			items.append(i->items(&menu));
		std::sort(items.begin(), items.end(), [](const auto &a, const auto &b) { return a.first < b.first; });

		auto *titleAction = new QWidgetAction(&menu);
		auto *titleLabel = new QLabel(trText("MainFrame.SideBar.Help.Title"), &menu);
		titleLabel->setObjectName(QStringLiteral("helpMenuTitleLabel"));
		titleLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
		titleAction->setDefaultWidget(titleLabel);
		menu.addAction(titleAction);

		static constexpr pls::PrismInfoMenuItemId kSeparatorBoundaries[] = {
			pls::PrismInfoMenuItemId::NoticesAndUpdates,
			pls::PrismInfoMenuItemId::PrismPolicy,
			pls::PrismInfoMenuItemId::ProgramInfo,
		};

		pls::PrismInfoMenuItemId previousId = pls::PrismInfoMenuItemId::UserGuide;
		bool hasPreviousItem = false;
		for (auto &[id, action] : items) {
			if (hasPreviousItem) {
				for (const auto boundary : kSeparatorBoundaries) {
					if (static_cast<int>(id) >= static_cast<int>(boundary) && static_cast<int>(previousId) < static_cast<int>(boundary)) {
						menu.addSeparator();
						break;
					}
				}
			}
			menu.addAction(action);
			previousId = id;
			hasPreviousItem = true;
		}

		// Translate Tab/Shift+Tab into up/down selection so every menu item
		// (regular QActions and embedded rows alike) gets the selected state.
		PrismInfoMenuKeyFilter menuKeyFilter(&menu);
		for (auto *action : menu.actions())
			if (auto *widgetAction = qobject_cast<QWidgetAction *>(action))
				if (auto *row = widgetAction->defaultWidget())
					menuKeyFilter.watch(row);

		menu.exec(QCursor::pos());
		const auto pendingAction = menu.property(PendingPrismInfoActionProperty).value<QPointer<QAction>>();
		sideBar->setChecked(this, false);
		if (pendingAction)
			pendingAction->trigger();
	}
};

class PrismInfoImpl : public pls::IPrismInfo {

public:
	~PrismInfoImpl() override = default;

	QWidget *prismInfoButton() const
	{
		if (auto sideBar = pls_query_instance<pls::ISideBar>(pls::IID::SideBar); sideBar)
			return sideBar->widget(pls::SideBarButtonIndex::PRISMInfo);
		return nullptr;
	}

	void setBadgeVisible(pls::PrismInfoButtonBadgeId id, bool visible) override
	{
		auto prismInfoButton = this->prismInfoButton();
		if (!prismInfoButton)
			return;

		auto badges = pls_query_instances<pls::IPrismInfoButtonBadge>(pls::IID::PrismInfoButtonBadge);
		auto iter = std::find_if(badges.begin(), badges.end(), [id](const auto &i) { return i->id() == id; });
		if (iter == badges.end())
			return;

		if (auto badgeWidget = (*iter)->widget(prismInfoButton); badgeWidget) {
			if (badgeWidget->parentWidget() != prismInfoButton)
				badgeWidget->setParent(prismInfoButton);
			badgeWidget->setGeometry((*iter)->geometry(prismInfoButton->rect()));
			badgeWidget->setVisible(visible);
		}
	}
	void hideAllBadges() override
	{
		auto prismInfoButton = this->prismInfoButton();
		if (!prismInfoButton)
			return;

		auto badges = pls_query_instances<pls::IPrismInfoButtonBadge>(pls::IID::PrismInfoButtonBadge);
		for (const auto badge : badges)
			if (auto badgeWidget = badge->widget(prismInfoButton); badgeWidget)
				badgeWidget->hide();
	}
};

class PrismInfoMenuItems : public pls::IPrismInfoMenuItems {
public:
	QList<QPair<pls::PrismInfoMenuItemId, QAction *>> items(QMenu *menu) const override
	{
		QList<QPair<pls::PrismInfoMenuItemId, QAction *>> items;

		auto addUrlAction = [menu, &items](pls::PrismInfoMenuItemId id, const QString &title, const QString &iconPath, const QString &url) {
			auto action = new QAction(QIcon(iconPath), title, menu);
			QObject::connect(action, &QAction::triggered, [title, url]() { openPrismInfoUrl(url, title); });
			items.append({id, action});
		};
		auto addOpenSourceLicenseAction = [menu, &items](pls::PrismInfoMenuItemId id, const QString &title, const QString &iconPath) {
			auto action = new QAction(QIcon(iconPath), title, menu);
			QObject::connect(action, &QAction::triggered, []() { showOpenSourceLicenseDialog(); });
			items.append({id, action});
		};
		auto addProgramInfoAction = [menu, &items](pls::PrismInfoMenuItemId id, const QString &title, const QString &iconPath) {
			auto *action = new QWidgetAction(menu);
			action->setText(title);
			QObject::connect(action, &QAction::triggered, []() { showProgramInfoDialog(); });
			auto *row = new ProgramInfoActionWidget(action, title, iconPath, menu);
			row->setMenuSource(menu);
			action->setDefaultWidget(row);
			items.append({id, action});
		};

		addUrlAction(pls::PrismInfoMenuItemId::UserGuide, trText("MainFrame.SideBar.Help.UserGuide"), prismInfoMenuImagePath("ic-helpmenu-userguide.svg"),
			     QStringLiteral("https://guide.prismlive.com/"));
		addUrlAction(pls::PrismInfoMenuItemId::PrismFAQ, trText("MainFrame.SideBar.Help.PrismFAQ"), prismInfoMenuImagePath("ic-helpmenu-faq.svg"),
			     QStringLiteral("https://prismlive.com/%1/faq/faq.html?app=pcapp").arg(prismInfoSupportLanguage()));
		addUrlAction(pls::PrismInfoMenuItemId::PrismWebsite, trText("MainFrame.SideBar.Help.PrismWebsite"), prismInfoMenuImagePath("ic-helpmenu-website.svg"), prismInfoWebsiteUrl());
		addUrlAction(pls::PrismInfoMenuItemId::PrismPolicy, trText("Basic.MainMenu.Help.Prism.Policy"), prismInfoMenuImagePath("ic_prismPrivacyPolicy_off_normal.svg"),
			     QStringLiteral("https://guide.prismlive.com/legal/privacy-policy"));
		addUrlAction(pls::PrismInfoMenuItemId::PrismDiscord, trText("MainFrame.SideBar.Help.Discord"), prismInfoMenuImagePath("ic-helpmenu-discord.svg"),
			     QStringLiteral("https://discord.com/invite/e2HsWnf48R"));
		addOpenSourceLicenseAction(pls::PrismInfoMenuItemId::OpenSourceLicense, trText("Basic.MainMenu.Help.OpenSourceLicense"), prismInfoMenuImagePath("ic_openSourceLicense_off_normal.svg"));
		addProgramInfoAction(pls::PrismInfoMenuItemId::ProgramInfo, trText("MainFrame.SideBar.Help.ProgramInfo"), prismInfoMenuImagePath("ic-helpmenu-update.svg"));

		return items;
	}
};

namespace {
std::shared_ptr<PRISMInfo> g_prismInfo;
std::shared_ptr<PrismInfoImpl> g_prismInfoImpl;
std::shared_ptr<PrismInfoMenuItems> g_prismInfoMenuItems;
}

PLS_DECLARE_MODULE()
OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("prism-info", "en-US")
MODULE_EXPORT const char *obs_module_description(void)
{
	return "PRISM info";
}

const char *obs_module_name()
{
	return "prism-info";
}

bool obs_module_load(void)
{
	pls_init_css();
	hideObsHelpMenuActions();
	obs_frontend_add_event_callback(onFrontendEvent, nullptr);
	g_prismInfo = std::make_shared<PRISMInfo>();
	pls_register_instance(g_prismInfo);
	g_prismInfoImpl = std::make_shared<PrismInfoImpl>();
	pls_register_instance(g_prismInfoImpl);
	g_prismInfoMenuItems = std::make_shared<PrismInfoMenuItems>();
	pls_register_instance(g_prismInfoMenuItems);
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(onFrontendEvent, nullptr);
	pls_unregister_instance(g_prismInfoMenuItems);
	pls_unregister_instance(g_prismInfoImpl);
	pls_unregister_instance(g_prismInfo);
	g_prismInfoMenuItems.reset();
	g_prismInfoImpl.reset();
	g_prismInfo.reset();
}
