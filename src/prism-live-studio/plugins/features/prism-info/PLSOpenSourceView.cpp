/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSOpenSourceView.h"

#include <PluginCSS.h>
#include <obs-module.h>

#include <QDesktopServices>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace {
constexpr int DialogWidth = 720;
constexpr int DialogHeight = 398;

QString trText(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

void addLicense(QTabWidget *tabs, const QString &component, const QString &path)
{
	QFile file(path);
	auto *text = new QPlainTextEdit(tabs);
	text->setReadOnly(true);
	text->setPlainText(file.open(QIODevice::ReadOnly | QIODevice::Text) ? QString::fromUtf8(file.readAll()) : trText("OpenSourceLicense.Error.NotFound"));
	tabs->addTab(text, component);
}
}

PLSOpenSourceView::PLSOpenSourceView(QWidget *parent) : QDialog(parent)
{
	setObjectName(QStringLiteral("PLSOpenSourceView"));
	setWindowTitle(trText("Basic.MainMenu.Help.OpenSourceLicense"));
	setModal(true);
	setFixedSize(DialogWidth, DialogHeight);

	auto *mainLayout = new QVBoxLayout(this);
	mainLayout->setContentsMargins(0, 0, 0, 0);
	mainLayout->setSpacing(0);

	mainLayout->addSpacing(30);

	auto *contentFrame = new QFrame(this);
	contentFrame->setObjectName(QStringLiteral("contentFrame"));
	auto *contentLayout = new QHBoxLayout(contentFrame);
	contentLayout->setContentsMargins(25, 0, 25, 0);
	contentLayout->setSpacing(0);

	auto *licenses = new QTabWidget(contentFrame);
	licenses->setFixedHeight(248);
	addLicense(licenses, QStringLiteral("OBS Studio"), QStringLiteral(":/prism-info/licenses/obs-studio/COPYING"));
	auto *spout = obs_get_module("win-spout2");
	if (!spout)
		spout = obs_get_disabled_module("win-spout2");
	if (spout) {
		addLicense(licenses, QStringLiteral("win-spout2"), QStringLiteral(":/prism-info/licenses/win-spout2/LICENSE"));
		const BPtr<char> sdkNotice = obs_find_module_file(spout, "LICENSE-Spout2.txt");
		if (sdkNotice.Get())
			addLicense(licenses, QStringLiteral("Spout2 SDK"), QString::fromUtf8(sdkNotice.Get()));
	}
	contentLayout->addWidget(licenses);
	mainLayout->addWidget(contentFrame);

	auto *lineView = new QFrame(this);
	lineView->setObjectName(QStringLiteral("lineView"));
	lineView->setFixedHeight(1);
	mainLayout->addSpacing(30);
	mainLayout->addWidget(lineView);

	auto *bottomFrame = new QFrame(this);
	bottomFrame->setObjectName(QStringLiteral("bottomFrame"));
	bottomFrame->setFixedHeight(89);
	auto *bottomLayout = new QHBoxLayout(bottomFrame);
	bottomLayout->setContentsMargins(0, 19, 0, 30);
	bottomLayout->setSpacing(0);
	bottomLayout->addStretch();

	const BPtr<char> noticeIndex = obs_module_file("licenses/index.html");
	if (noticeIndex.Get()) {
		auto *notices = new QPushButton(trText("OpenSourceLicense.ThirdParty"), bottomFrame);
		const QUrl url = QUrl::fromLocalFile(QFileInfo(QString::fromUtf8(noticeIndex.Get())).absoluteFilePath());
		connect(notices, &QPushButton::clicked, this, [this, url]() {
			if (!QDesktopServices::openUrl(url))
				QMessageBox::information(this, windowTitle(), trText("OpenSourceLicense.Error.NotFound"));
		});
		bottomLayout->addWidget(notices);
		bottomLayout->addSpacing(12);
	}

	auto *closeButton = new QPushButton(trText("Close"), bottomFrame);
	closeButton->setObjectName(QStringLiteral("closeButton"));
	closeButton->setCursor(Qt::PointingHandCursor);
	closeButton->setFixedSize(175, 40);
	connect(closeButton, &QPushButton::clicked, this, &QDialog::accept);
	bottomLayout->addWidget(closeButton);
	bottomLayout->addStretch();
	mainLayout->addWidget(bottomFrame);

	pls_use_css(this, QStringLiteral("PLSOpenSourceView"));
}
