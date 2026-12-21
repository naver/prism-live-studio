/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "sp-loading-overlay.hpp"
#include "sp-locale.hpp"
#include "sp-css.hpp"
#include "pls-prism-data.h"

#include <PLSLoadingAnimation.h>
#include <libprism.h>

#include <QString>
#include <QLabel>
#include <QHideEvent>
#include <QShowEvent>
#include <QVBoxLayout>

SPLoadingOverlay::SPLoadingOverlay(QWidget *parent, int iconSize) : SPLoadingOverlay(parent, iconSize, false)
{
}

SPLoadingOverlay::SPLoadingOverlay(QWidget *parent, int iconSize, bool showLoadingText, bool followTheme) : QWidget(parent), m_iconSize(qMax(1, iconSize)), m_followTheme(followTheme)
{
	setObjectName(QStringLiteral("spLoadingOverlay"));
	setAttribute(Qt::WA_StyledBackground, true);

	m_loadingIcon = new QLabel(this);
	m_loadingIcon->setObjectName(QStringLiteral("spLoadingIcon"));
	m_loadingIcon->setAlignment(Qt::AlignCenter);
	m_loadingIcon->setFixedSize(m_iconSize, m_iconSize);

	m_loadingText = new QLabel(this);
	m_loadingText->setObjectName(QStringLiteral("spLoadingText"));
	m_loadingText->setAlignment(Qt::AlignCenter);
	m_loadingText->setFixedHeight(20);
	m_loadingText->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
	m_loadingText->setText(QString::fromUtf8(pls_get_prism_text("Prism.Loading")));
	if (!showLoadingText)
		m_loadingText->hide();

	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(8);

	layout->addStretch();
	layout->addWidget(m_loadingIcon, 0, Qt::AlignHCenter);
	layout->addWidget(m_loadingText, 0, Qt::AlignHCenter);
	layout->addStretch();

	sp_init_css();
	pls_set_widget_css(this, {pls::Css{QStringLiteral("libsource-property"), {QStringLiteral("spl-loading-overlay")}}}, {QStringLiteral("Components")});

	connect(pls_event_bus(), &pls::EventBus::themeChanged, this, [this](const QString &, bool) {
		pls_async_call_mt(this, [this]() {
			if (m_isLoading && m_loadingAnimation) {
				stopLoading();
				startLoading();
			}
		});
	});
}

SPLoadingOverlay::~SPLoadingOverlay()
{
	stopLoading();
}

void SPLoadingOverlay::startLoading()
{
	if (m_loadingAnimation)
		return;

	const auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
	const auto style = m_followTheme && theme && theme->isLight() ? PLSLoadingAnimation::Style::Black : PLSLoadingAnimation::Style::White;
	m_loadingAnimation = std::make_unique<PLSLoadingAnimation>(style, [this](const QPixmap &pixmap) {
		if (m_loadingIcon)
			m_loadingIcon->setPixmap(pixmap.scaled(m_iconSize, m_iconSize, Qt::KeepAspectRatio, Qt::SmoothTransformation));
	});
	m_loadingAnimation->start();
	m_isLoading = true;
}

void SPLoadingOverlay::stopLoading()
{
	m_isLoading = false;

	if (m_loadingAnimation) {
		m_loadingAnimation->stop();
		m_loadingAnimation.reset();
	}
	if (m_loadingIcon)
		m_loadingIcon->clear();
}

void SPLoadingOverlay::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	startLoading();
}

void SPLoadingOverlay::hideEvent(QHideEvent *event)
{
	stopLoading();
	QWidget::hideEvent(event);
}
