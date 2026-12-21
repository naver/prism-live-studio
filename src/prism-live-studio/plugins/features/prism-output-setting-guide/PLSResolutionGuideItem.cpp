/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSResolutionGuideItem.h"
#include "PLSOutputSettingGuideIcon.h"
#include "PLSOutputSettingGuideUtils.h"
#include "PLSResolutionConst.h"
#include "ui_PLSResolutionGuideItem.h"
#include <IOBSThemeAPI.h>
#include <InstanceManager.h>
#include <libutils-api.h>
#include <QApplication>
#include <QColor>
#include <QDesktopServices>
#include <QLabel>
#include <QPalette>
#include <QRegularExpression>
#include <QStringList>
#include <QUrl>

namespace {
constexpr int kCustomChannelType = 3;

QString formattedPreferredResolution(const QString &resolution)
{
	const QRegularExpression pattern(QStringLiteral("(\\d+)\\s*x\\s*(\\d+)\\s*•\\s*(\\d+(?:\\.\\d+)?)\\s*fps"));
	const QRegularExpressionMatch match = pattern.match(resolution);
	if (!match.hasMatch())
		return resolution;

	return QStringLiteral("%1 × %2 • %3 fps").arg(match.captured(1), match.captured(2), match.captured(3));
}

bool isCustomChannelData(const QVariantMap &data)
{
	return data.value(resolution_const_space::g_dataType).toInt() >= kCustomChannelType;
}

QString highlightColor()
{
	if (auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI); theme) {
		const QColor color = theme->color(QStringLiteral("--highlight_color"));
		if (color.isValid())
			return color.name(QColor::HexRgb);
	}

	return QApplication::palette().color(QPalette::Active, QPalette::Link).name(QColor::HexRgb);
}

QString bulletListItem(const QString &content)
{
	return QStringLiteral(R"(<p style="margin:0 0 0 13px; text-indent:-9px;"><span style="font-size:12px; vertical-align:middle;">•</span>&ensp;&#8202;%1</p>)").arg(content);
}

}

PLSResolutionGuideItem::PLSResolutionGuideItem(QWidget *parent) : QFrame(parent), ui(std::make_unique<Ui::PLSResolutionGuideItem>())
{
	ui->setupUi(this);

	ui->TransmissionGuideLabel->setOpenExternalLinks(false);
	ui->TransmissionGuideLabel->setTextFormat(Qt::RichText);
	ui->TransmissionGuideLabel->setFocusPolicy(Qt::NoFocus);
	connect(ui->TransmissionGuideLabel, &QLabel::linkActivated, this,
		[](const QString &link) { pls_async_invoke_shutdown_tolerant([link]() { QDesktopServices::openUrl(QUrl(link, QUrl::TolerantMode)); }); });
}

PLSResolutionGuideItem::~PLSResolutionGuideItem() = default;

void PLSResolutionGuideItem::initialize(const QVariantMap &data)
{
	const QString platform = data.value(resolution_const_space::g_channelName).toString();
	const QString platformId = data.value(resolution_const_space::g_id).toString();
	const QString prefer = data.value(resolution_const_space::g_PreferResolution).toString();

	const QString badgePath = isCustomChannelData(data) ? pls_output_setting_guide::platformBadgeImagePath() : QString();
	ui->PlatformIcon->setPixmapPaths(pls_output_setting_guide::platformImagePath(platformId), badgePath);
	ui->PlatformNameLabel->setText(platform);
	ui->ResolutionLabel->setText(formattedPreferredResolution(prefer));

	QString html;
	const QString bitrateLink = data.value(resolution_const_space::g_BitrateGuide).toString();
	if (!bitrateLink.isEmpty())
		html = bulletListItem(QStringLiteral(R"(<a href="%1" style="color:%2; text-decoration:none;">%3</a>)")
				      .arg(bitrateLink.toHtmlEscaped(), highlightColor(), pls_output_setting_guide::text(QStringLiteral("ResolutionGuide.OfficialGuide")).arg(platform).toHtmlEscaped()));
	else
		html = localizedDescription(data);

	ui->TransmissionGuideLabel->setText(html);
}

int PLSResolutionGuideItem::recommendedOutputWidth() const
{
	return ui->ResolutionLabel->fontMetrics().horizontalAdvance(ui->ResolutionLabel->text());
}

void PLSResolutionGuideItem::setRecommendedOutputWidth(int width)
{
	ui->RecommendedOutputFrame->setFixedWidth(width);
}

QString PLSResolutionGuideItem::localizedDescription(const QVariantMap &data) const
{
	const QVariantMap descriptionMap = data.value(resolution_const_space::g_AllResolutionDecription).toMap();
	const QString languageKey = pls_get_current_language_short_str().toUpper();
	QString description = descriptionMap.value(languageKey).toString();
	if (description.isEmpty())
		description = descriptionMap.value(QStringLiteral("EN")).toString();

	if (description.trimmed().isEmpty())
		return QString();

	const QStringList lines = description.split(QRegularExpression(QStringLiteral("[\\r\\n]+")));
	QStringList listItems;
	for (const QString &line : lines) {
		const QString trimmedLine = line.trimmed();
		if (!trimmedLine.isEmpty())
			listItems.append(bulletListItem(trimmedLine.toHtmlEscaped()));
	}

	return listItems.join(QString());
}
