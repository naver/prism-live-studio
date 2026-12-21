/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSProgramInfoDialog.h"
#include "PLSPrismInfoResources.h"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <prism-version.h>
#include <libprism.h>

#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QVBoxLayout>
#include <functional>
#include <utility>

namespace {
constexpr int DialogWidth = 304;
constexpr int DialogHeight = 369;

QString trText(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

QString prismVersionText()
{
	return QStringLiteral("%1.%2.%3 Beta (Build %4)").arg(PRISM_VERSION_MAJOR).arg(PRISM_VERSION_MINOR).arg(PRISM_VERSION_PATCH).arg(PRISM_VERSION_BUILD);
}

}

PLSProgramInfoDialog::PLSProgramInfoDialog(QWidget *parent) : QDialog(parent)
{
	setObjectName(QStringLiteral("PLSProgramInfoDialog"));
	setWindowTitle(trText("MainFrame.SideBar.Help.ProgramInfo"));
	setModal(true);
	setFixedSize(DialogWidth, DialogHeight);

	auto *mainLayout = new QVBoxLayout(this);
	mainLayout->setContentsMargins(0, 0, 0, 0);
	mainLayout->setSpacing(0);

	mainLayout->addSpacing(45);

	auto *logoLayout = new QHBoxLayout();
	logoLayout->setContentsMargins(0, 0, 0, 0);
	logoLayout->setSpacing(0);
	logoLayout->addStretch();

	auto *logoLabel = new QLabel(this);
	logoLabel->setObjectName(QStringLiteral("logoLabel"));
	logoLabel->setFixedSize(175, 123);
	logoLabel->setAlignment(Qt::AlignCenter);
	logoLayout->addWidget(logoLabel);
	logoLayout->addStretch();
	mainLayout->addLayout(logoLayout);

	mainLayout->addSpacing(17);

	auto *versionLabel = new QLabel(prismVersionText(), this);
	versionLabel->setObjectName(QStringLiteral("versionLabel"));
	versionLabel->setFixedHeight(16);
	versionLabel->setAlignment(Qt::AlignCenter);
	mainLayout->addWidget(versionLabel);

	mainLayout->addSpacing(55);

	auto *rightLabel = new QLabel(QStringLiteral("@NAVER Corp. All right reserved."), this);
	rightLabel->setObjectName(QStringLiteral("rightLabel"));
	rightLabel->setFixedHeight(20);
	rightLabel->setAlignment(Qt::AlignCenter);
	mainLayout->addWidget(rightLabel);
	mainLayout->addStretch();

	pls_use_css(this, QStringLiteral("PLSProgramInfo"));
}
