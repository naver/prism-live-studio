/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLS_ALERT_VIEW_H
#define PLS_ALERT_VIEW_H

#include <qdialog.h>
#include <qdialogbuttonbox.h>
#include <qmap.h>
#include <qstring.h>

class QAbstractButton;
class QPushButton;
class QShowEvent;

namespace Ui {
class PLSAlertView;
}

class PLSAlertView final : public QDialog {
	Q_OBJECT

public:
	using Button = QDialogButtonBox::StandardButton;
	using Buttons = QDialogButtonBox::StandardButtons;

	// dismissable=false forces a choice: the title-bar close button is hidden and Esc /
	// Alt+F4 do nothing, so the alert can only be answered with one of its buttons. Use it
	// for questions whose subject has already changed and cannot be put back.
	explicit PLSAlertView(const QString &title, const QString &content, const QMap<Button, QString> &buttons, QWidget *parent = nullptr, Button defaultButton = Button::NoButton,
			      bool dismissable = true);
	~PLSAlertView() override;

	Button execAlert();

protected:
	void showEvent(QShowEvent *event) override;
	// Esc, Alt+F4 and the title-bar X all funnel through here; the buttons use done().
	void reject() override;

private:
	void activateCurrentButton();
	void onButtonClicked(QAbstractButton *button);

	Ui::PLSAlertView *m_ui = nullptr;
	QPushButton *m_defaultButton = nullptr;
	bool m_dismissable = true;
};

#endif // PLS_ALERT_VIEW_H
