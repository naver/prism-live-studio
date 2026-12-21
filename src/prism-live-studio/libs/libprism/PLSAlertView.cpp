/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSAlertView.h"
#include "ui_PLSAlertView.h"

#include <qabstractbutton.h>
#include <qapplication.h>
#include <qpushbutton.h>
#include <qshortcut.h>
#include <QShowEvent>
#include <liblog.h>

#include <libutils-api.h>

#include "CommonCSS.h"

namespace {
PLSAlertView::Buttons collectStandardButtons(const QMap<PLSAlertView::Button, QString> &buttons)
{
	PLSAlertView::Buttons standardButtons = PLSAlertView::Button::NoButton;
	for (auto i = buttons.cbegin(), end = buttons.cend(); i != end; ++i) {
		if (i.key() != PLSAlertView::Button::NoButton)
			standardButtons.setFlag(i.key());
	}
	return standardButtons;
}
}

PLSAlertView::PLSAlertView(const QString &title, const QString &content, const QMap<Button, QString> &buttons, QWidget *parent, Button defaultButton, bool dismissable)
	: QDialog(parent), m_ui(pls_new<Ui::PLSAlertView>()), m_dismissable(dismissable)
{
	m_ui->setupUi(this);
	setProperty("buttonCount", QString::number(buttons.size()));
	setFixedWidth(410);
	setWindowTitle(title);
	if (!m_dismissable) {
		// Title bar with the title and nothing else. Dropping WindowSystemMenuHint is what
		// actually removes the X on Windows; clearing WindowCloseButtonHint alone only greys
		// it out. Must be set before the first show, or the window gets recreated.
		setWindowFlags(Qt::Dialog | Qt::CustomizeWindowHint | Qt::WindowTitleHint);
	}
	pls_use_common_css(this, {QStringLiteral("PLSAlertView")});

	m_ui->message->setText(content);
	m_ui->buttonBox->setStandardButtons(collectStandardButtons(buttons));
	PLS_INFO("PLSAlertView", "alert msg = %s", qUtf8Printable(content));
	for (auto i = buttons.cbegin(), end = buttons.cend(); i != end; ++i) {
		if (QPushButton *button = m_ui->buttonBox->button(i.key())) {
			button->setText(i.value());
			button->setAutoDefault(false);
			button->setDefault(false);
			if (i.key() == defaultButton)
				m_defaultButton = button;
		}
	}
	if (m_defaultButton)
		m_defaultButton->setDefault(true);

	connect(m_ui->buttonBox, &PLSDialogButtonBox::clicked, this, &PLSAlertView::onButtonClicked);
	auto *returnShortcut = new QShortcut(QKeySequence(Qt::Key_Return), this);
	connect(returnShortcut, &QShortcut::activated, this, &PLSAlertView::activateCurrentButton);
	auto *enterShortcut = new QShortcut(QKeySequence(Qt::Key_Enter), this);
	connect(enterShortcut, &QShortcut::activated, this, &PLSAlertView::activateCurrentButton);
}

PLSAlertView::~PLSAlertView()
{
	pls_delete(m_ui, nullptr);
}

PLSAlertView::Button PLSAlertView::execAlert()
{
	if (m_ui->buttonBox->buttons().isEmpty())
		return Button::NoButton;
	return static_cast<Button>(exec());
}

void PLSAlertView::showEvent(QShowEvent *event)
{
	adjustSize();
	setFixedHeight(height());
	QDialog::showEvent(event);
	if (m_defaultButton)
		m_defaultButton->setFocus();
}

void PLSAlertView::reject()
{
	// Swallowing reject() disables Esc, Alt+F4 and the X in one place: QDialog routes all
	// three through it. QDialog::closeEvent() then sees the dialog still visible and ignores
	// the close, so the alert stays up until a button is pressed.
	if (m_dismissable)
		QDialog::reject();
}

void PLSAlertView::activateCurrentButton()
{
	if (!isEnabled() || !isVisible() || QApplication::keyboardModifiers() != Qt::NoModifier)
		return;

	if (auto *button = qobject_cast<QPushButton *>(focusWidget()); button && m_ui->buttonBox->isAncestorOf(button) && button->isEnabled()) {
		button->animateClick();
		return;
	}
	if (m_defaultButton && m_defaultButton->isEnabled() && m_defaultButton->isVisible())
		m_defaultButton->animateClick();
}

void PLSAlertView::onButtonClicked(QAbstractButton *button)
{
	done(static_cast<int>(m_ui->buttonBox->standardButton(button)));
}
