/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSRtmpDialog.h"

#include "CustomRtmpLocale.h"
#include "IChannelDashboard.h"
#include "PLSRtmpChannelView.h"

#include "ui_PLSRtmpDialog.h"

#include <QPushButton>
#include <libprism.h>

#include <utility>

namespace {
constexpr int LEGACY_DIALOG_WIDTH = 720;
constexpr int LEGACY_DIALOG_HEIGHT = 710;
constexpr int LEGACY_TITLE_BAR_HEIGHT = 34;
} // namespace

PLSRtmpDialog::PLSRtmpDialog(CustomRtmpDialogMode mode, const CustomRtmpChannelData &initialData, const QString &presetName, QWidget *parent)
	: QDialog(parent), ui(new Ui::PLSRtmpDialog)
{
	ui->setupUi(this);
	pls_use_css(this, {QStringLiteral("PLSRTMPChannelView")});
	setWindowFlags(Qt::Dialog | Qt::CustomizeWindowHint | Qt::WindowTitleHint | Qt::WindowCloseButtonHint);
	setFixedSize(LEGACY_DIALOG_WIDTH, LEGACY_DIALOG_HEIGHT - LEGACY_TITLE_BAR_HEIGHT);

	m_view = new PLSRtmpChannelView(mode, PLSRtmpChannelView::ViewOwner::Dialog, initialData, presetName, this);
	ui->channelViewLayout->addWidget(m_view);

	setWindowTitle(mode == CustomRtmpDialogMode::Edit ? customRtmpTr("Channels.RTMPEdit") : customRtmpTr("Channels.RTMPadd.titlebar"));

	// Translate Save/Cancel button text via the module locale (the .ui uses
	// notr="true", so the text must be set here for multi-language support).
	ui->SaveBtn->setText(customRtmpTr("Save"));
	ui->CancelBtn->setText(customRtmpTr("Cancel"));

	connect(ui->SaveBtn, &QPushButton::clicked, this, &PLSRtmpDialog::onSaveClicked);
	connect(ui->CancelBtn, &QPushButton::clicked, this, &PLSRtmpDialog::onCancelClicked);
	// UX: Save remains active so missing required fields are reported in the
	// Notice dialog when the user clicks it.
	ui->SaveBtn->setEnabled(true);
#if defined(Q_OS_MACOS)
	ui->horizontalLayout->addWidget(ui->SaveBtn);
#endif
}

PLSRtmpDialog::~PLSRtmpDialog()
{
	delete ui;
}

CustomRtmpChannelData PLSRtmpDialog::data() const
{
	return m_view->data();
}

void PLSRtmpDialog::setNameValidator(std::function<bool(const QString &name, QString *errorText)> validator)
{
	m_view->setNameValidator(std::move(validator));
}

void PLSRtmpDialog::onSaveClicked()
{
	auto validation = m_view->validateSubmission();
	if (!validation.success) {
		if (auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard))
			dashboard->showSimpleError(this, validation.errorMessage);
		return;
	}
	validation = m_view->validateName();
	if (!validation.success) {
		if (auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard))
			dashboard->showSimpleError(this, validation.errorMessage);
		return;
	}
	validation = m_view->validateStreamKey();
	if (!validation.success) {
		if (auto dashboard = pls_query_instance<pls::IChannelDashboard>(pls::IID::ChannelDashboard))
			dashboard->showSimpleError(this, validation.errorMessage);
		return;
	}

	switch (m_view->submit(validation)) {
	case PLSRtmpChannelView::SubmitResult::Accepted:
		accept();
		break;
	case PLSRtmpChannelView::SubmitResult::Rejected:
		reject();
		break;
	case PLSRtmpChannelView::SubmitResult::KeepOpen:
		break;
	}
}

void PLSRtmpDialog::onCancelClicked()
{
	reject();
}
