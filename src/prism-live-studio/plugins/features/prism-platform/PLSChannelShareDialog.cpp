/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSChannelShareDialog.h"
#include "ui_PLSChannelShareDialog.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QEvent>
#include <QFont>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QTimer>

#include <obs-module.h>

#include <liblog.h>
#include <libprism.h>
#include <libutils-api.h>
#include <pls-net-url.hpp>

namespace {
constexpr auto kLogModule = "PLSChannelShareDialog";
}

PLSChannelShareDialog::PLSChannelShareDialog(const QString &channelName, const QString &sharedUrl, QWidget *parent)
	: QDialog(parent),
	  ui(std::make_unique<Ui::PLSChannelShareDialog>()),
	  m_sharedUrlText(sharedUrl.trimmed()),
	  m_sharedUrl(m_sharedUrlText),
	  m_facebookUrl(createFacebookUrl(m_sharedUrlText)),
	  m_xUrl(createXUrl(channelName, m_sharedUrlText))
{
	ui->setupUi(this);
	setAttribute(Qt::WA_DeleteOnClose, true);
	pls_use_css(this, {QStringLiteral("PLSChannelShareDialog")});
	setFixedSize(462, 189);
	// Keep the share row fixed even when a platform returns a long broadcast URL.
	// The URL label is elided to the available width; it must not resize UrlButton
	// and overlap the adjacent social buttons.
	ui->UrlButton->setFixedSize(330, 40);
	ui->FacebookButton->setFixedSize(40, 40);
	ui->XButton->setFixedSize(40, 40);
	if (auto *topLevel = parent ? parent->window() : nullptr)
		move(topLevel->geometry().center() - rect().center());

	const QString title = QString::fromUtf8(obs_module_text("Channels.ShareBroadcast"));
	ui->TitleLabel->setText(title);
	setWindowTitle(title);

	ui->CopyLabel->setText(QString::fromUtf8(obs_module_text("Channels.Copy")));
	ui->UrlButton->setToolTip(m_sharedUrlText);
	ui->UrlButton->setAccessibleName(m_sharedUrlText);
	ui->UrlTextLabel->setToolTip(m_sharedUrlText);
	ui->UrlTextLabel->setAccessibleName(m_sharedUrlText);
	ui->UrlTextLabel->setCursor(Qt::PointingHandCursor);
	ui->UrlTextLabel->installEventFilter(this);
	ui->FacebookButton->setToolTip(QString::fromUtf8(obs_module_text("Channels.FacebookShareTip")));
	ui->FacebookButton->setAccessibleName(ui->FacebookButton->toolTip());
	ui->XButton->setToolTip(QString::fromUtf8(obs_module_text("Channels.TwitterShareTip")));
	ui->XButton->setAccessibleName(ui->XButton->toolTip());

	const bool enabled = isSupportedUrl(m_sharedUrl);
	ui->UrlButton->setEnabled(enabled);
	ui->FacebookButton->setEnabled(enabled && isSupportedUrl(m_facebookUrl));
	ui->XButton->setEnabled(enabled && isSupportedUrl(m_xUrl));
	if (!enabled)
		PLS_ERROR(kLogModule, "cannot share an invalid broadcast URL");

	m_copiedResetTimer = new QTimer(this);
	m_copiedResetTimer->setSingleShot(true);
	m_copiedResetTimer->setInterval(1500);
	connect(m_copiedResetTimer, &QTimer::timeout, this, [this]() { ui->CopyLabel->setText(QString::fromUtf8(obs_module_text("Channels.Copy"))); });

	connect(ui->UrlButton, &QPushButton::clicked, this, [this]() { copySharedUrlToClipboard(); });
	connect(ui->FacebookButton, &QPushButton::clicked, this, [this]() { openExternalUrl(m_facebookUrl, "Facebook share"); });
	connect(ui->XButton, &QPushButton::clicked, this, [this]() { openExternalUrl(m_xUrl, "X share"); });

	updateUrlText();
}

PLSChannelShareDialog::~PLSChannelShareDialog() = default;

bool PLSChannelShareDialog::event(QEvent *event)
{
	if (event->type() == QEvent::WindowDeactivate) {
		close();
		return true;
	}
	return QDialog::event(event);
}

bool PLSChannelShareDialog::eventFilter(QObject *watched, QEvent *event)
{
	if (watched == ui->UrlTextLabel) {
		if (event->type() == QEvent::Enter) {
			auto font = ui->UrlTextLabel->font();
			font.setUnderline(true);
			ui->UrlTextLabel->setFont(font);
		} else if (event->type() == QEvent::Leave) {
			auto font = ui->UrlTextLabel->font();
			font.setUnderline(false);
			ui->UrlTextLabel->setFont(font);
		} else if (event->type() == QEvent::Resize) {
			updateUrlText();
		} else if (event->type() == QEvent::MouseButtonRelease) {
			// Consume the click here so it does not bubble up to the enclosing UrlButton,
			// which otherwise copies the link to the clipboard for the same physical click.
			// Only the left button opens the link; right/middle-button releases fall through
			// instead of being silently swallowed.
			if (const auto *mouseEvent = static_cast<QMouseEvent *>(event); mouseEvent->button() == Qt::LeftButton) {
				openExternalUrl(m_sharedUrl, "shared link");
				return true;
			}
		}
	}
	return QDialog::eventFilter(watched, event);
}

bool PLSChannelShareDialog::isSupportedUrl(const QUrl &url)
{
	const QString scheme = url.scheme();
	const bool http = scheme.compare(QStringLiteral("http"), Qt::CaseInsensitive) == 0;
	const bool https = scheme.compare(QStringLiteral("https"), Qt::CaseInsensitive) == 0;
	return url.isValid() && !url.host().isEmpty() && (http || https);
}

QUrl PLSChannelShareDialog::createFacebookUrl(const QString &sharedUrl)
{
	if (g_facebookShareUrl.isEmpty())
		return {};
	const QString encodedUrl = QString::fromLatin1(QUrl::toPercentEncoding(sharedUrl));
	return QUrl(g_facebookShareUrl.arg(encodedUrl));
}

QUrl PLSChannelShareDialog::createXUrl(const QString &channelName, const QString &sharedUrl)
{
	if (g_twitterShareUrl.isEmpty())
		return {};
	const QString shareText = channelName + QStringLiteral(" Broadcast Share ");
	const QString encodedText = QString::fromLatin1(QUrl::toPercentEncoding(shareText));
	const QString encodedUrl = QString::fromLatin1(QUrl::toPercentEncoding(sharedUrl));
	return QUrl(g_twitterShareUrl.arg(encodedText, encodedUrl));
}

void PLSChannelShareDialog::openExternalUrl(const QUrl &url, const char *action)
{
	if (!isSupportedUrl(url)) {
		PLS_ERROR(kLogModule, "cannot open invalid %s URL", action);
		return;
	}
	if (!QDesktopServices::openUrl(url))
		PLS_ERROR(kLogModule, "failed to open external browser for %s", action);
}

void PLSChannelShareDialog::updateUrlText()
{
	const int availableWidth = ui->UrlTextLabel->width();
	if (availableWidth <= 0)
		return;
	const QString elidedText = ui->UrlTextLabel->fontMetrics().elidedText(m_sharedUrlText, Qt::ElideRight, availableWidth);
	ui->UrlTextLabel->setText(elidedText);
}

void PLSChannelShareDialog::copySharedUrlToClipboard()
{
	if (!isSupportedUrl(m_sharedUrl)) {
		PLS_ERROR(kLogModule, "cannot copy an invalid broadcast URL");
		return;
	}
	QGuiApplication::clipboard()->setText(m_sharedUrlText);

	ui->CopyLabel->setText(QString::fromUtf8(obs_module_text("Channels.Copied")));
	m_copiedResetTimer->start();
}
