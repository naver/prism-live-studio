/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#if !defined(PLSSIDEBAR_H)
#define PLSSIDEBAR_H

#include <qframe.h>
#include <qboxlayout.h>
#include <qpointer.h>

#include <ISideBar.h>

class QMainWindow;
class QMenuBar;
class QToolBar;
class QToolButton;
class QStatusBar;
class QVBoxLayout;

class PLSSideBar : public QFrame {
	Q_OBJECT

public:
	explicit PLSSideBar(QWidget *parent = nullptr);

public:
	static PLSSideBar *instance();

public:
	void init(QMainWindow *mainWindow, QToolBar *sideBarToolBar);
	void loadButtons();

	pls::ISideBarButtonPtr button(pls::SideBarButtonIndex index) const;
	QWidget *widget(pls::SideBarButtonIndex index) const;
	QWidget *bottomButtonsAnchor() const;
	bool getButton(QPair<pls::ISideBarToolButtonPtr, QWidget *> &toolButton, pls::SideBarButtonIndex index) const;
	bool getButton(QPair<pls::ISideBarCustomButtonPtr, QWidget *> &toolButton, pls::SideBarButtonIndex index) const;
	bool isChecked(pls::SideBarButtonIndex index) const;
	void setChecked(pls::SideBarButtonIndex index, bool checked);
	void updateIcon(pls::SideBarButtonIndex index);

private:
	void addButtons(QVBoxLayout *layout, const pls::ISideBarButtons &buttons);
	void addToolButton(QVBoxLayout *layout, pls::ISideBarToolButtonPtr button);
	void addCustomButton(QVBoxLayout *layout, pls::ISideBarCustomButtonPtr button);
	void addSeparator(QVBoxLayout *layout, int height);
	QString buildButtonStyleSheet() const;
	void refreshThemeStyles();

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	QMainWindow *m_mainWindow = nullptr;
	QMenuBar *m_menuBar = nullptr;
	QToolBar *m_sideBarToolBar = nullptr;
	QStatusBar *m_statusBar = nullptr;
	QPointer<QWidget> m_scrollContent;
	QPointer<QWidget> m_bottomButtonsAnchor;
	QList<QPair<pls::ISideBarButtonPtr, QWidget *>> m_buttons;
	QList<QPointer<QWidget>> m_separators;
};

class SideBarImpl : public pls::ISideBar {
	QPointer<PLSSideBar> m_sideBar;

public:
	explicit SideBarImpl(PLSSideBar *sideBar);

public:
	pls::ISideBarButtonPtr button(pls::SideBarButtonIndex index) const override;
	QWidget *widget(pls::SideBarButtonIndex index) const override;
	bool isChecked(pls::SideBarButtonIndex index) override;
	void setChecked(pls::SideBarButtonIndex index, bool checked) override;
	void updateIcon(pls::SideBarButtonIndex index) override;
	void setStyleSheet(pls::SideBarButtonIndex index, const QString &styleSheet) override;
};

#endif // PLSSIDEBAR_H
