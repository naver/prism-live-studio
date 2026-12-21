/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSYoutubeHelper.h"

#include "PLSAPIYoutube.h"
#include "YouTubePlatform.h"
#include "YouTubeConfig.h"

#include <QDesktopServices>
#include <QFile>
#include <QIODevice>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaEnum>
#include <QUrl>

#include <InstanceManager.h>
#include <liblog.h>
#include <libprism.h>
#include <obs-frontend-api.h>
#include <util/bmem.h>

#include <memory>

namespace {

constexpr auto kYoutubeErrorResource = "resources/YouTube.json";

bool isNetworkError(const YoutubeErrorHandle::NetworkData &netData)
{
	if (netData.statusCode <= 0) {
		return true;
	}
	return QNetworkReply::ConnectionRefusedError <= netData.netError && netData.netError <= QNetworkReply::UnknownNetworkError;
}

QDialogButtonBox::StandardButton dialogButtonFromString(const QString &name)
{
	const auto metaEnum = QMetaEnum::fromType<QDialogButtonBox::StandardButtons>();
	const int value = metaEnum.keyToValue(name.toUtf8().constData());
	if (value < 0)
		return QDialogButtonBox::NoButton;
	return static_cast<QDialogButtonBox::StandardButton>(value);
}

QString dialogButtonText(QDialogButtonBox::StandardButton button)
{
	switch (button) {
	case QDialogButtonBox::Ok:
		return QStringLiteral("OK");
	case QDialogButtonBox::Cancel:
		return QStringLiteral("Cancel");
	case QDialogButtonBox::Close:
		return QStringLiteral("Close");
	case QDialogButtonBox::Yes:
		return QStringLiteral("Yes");
	case QDialogButtonBox::No:
		return QStringLiteral("No");
	case QDialogButtonBox::Open:
		return QStringLiteral("Open");
	case QDialogButtonBox::Help:
		return QStringLiteral("Help");
	default:
		return QStringLiteral("OK");
	}
}

QString jsonValueToString(const QJsonValue &value)
{
	if (value.isString())
		return value.toString();
	if (value.isDouble())
		return QString::number(value.toInt());
	return {};
}

std::shared_ptr<YouTubePlatform> currentYoutubePlatform()
{
	const auto platform = pls_query_instance<pls::ILivePlatform>(pls::IID::LivePlatform, pls::PlatformId::YouTube);
	return std::dynamic_pointer_cast<YouTubePlatform>(platform);
}

} // namespace

YoutubeErrorHandle::YoutubeErrorHandle()
{
	char *rawPath = obs_module_file(kYoutubeErrorResource);
	if (!rawPath) {
		PLS_WARN(MODULE_PlatformService, "YoutubeErrorHandle: failed to locate %s", kYoutubeErrorResource);
		return;
	}

	const QString path = QString::fromUtf8(rawPath);
	bfree(rawPath);

	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) {
		PLS_WARN(MODULE_PlatformService, "YoutubeErrorHandle: failed to open %s", path.toUtf8().constData());
		return;
	}

	QJsonParseError parseError;
	const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
	if (!document.isArray()) {
		PLS_WARN(MODULE_PlatformService, "YoutubeErrorHandle: invalid YouTube error JSON: %s", parseError.errorString().toUtf8().constData());
		return;
	}

	m_roots = document.array();
}

YoutubeErrorHandle &YoutubeErrorHandle::instance()
{
	static YoutubeErrorHandle handle;
	return handle;
}

QString YoutubeErrorHandle::formatText(const QString &text)
{
	const auto platform = currentYoutubePlatform();
	const QString displayName = platform ? platform->displayName() : QStringLiteral("YouTube");
	const QString youtubeLiveId = platform ? platform->getSelectData()._id : QString{};

	QString formatted = trText(text.toUtf8().constData());
	if (formatted.isEmpty())
		formatted = text;
	formatted.replace(QStringLiteral("%1"), displayName);
	formatted.replace(QStringLiteral("{{youtubeLiveId}}"), youtubeLiveId);
	formatted.replace(QStringLiteral("{{youtubeStudioManagerUrl}}"), pls::platform_url::expanded(g_plsYoutubeStudioManagerUrl, youtubeLiveId));
	formatted.replace(QStringLiteral("{{youtubeLiveHelpUrl}}"), pls::platform_url::configured(g_plsYoutubeLiveHelpUrl));
	formatted.replace(QStringLiteral("{{youtubePrismHelpUrl}}"), pls::platform_url::configured(g_plsYoutubePrismHelpUrl));
	formatted.replace(QStringLiteral("{{youtubeDashboardUrl}}"), pls::platform_url::configured(g_plsYoutubeDashboardUrl));
	const QString featuresUrl = pls::platform_url::configured(g_plsYoutubeFeaturesUrl);
	if (featuresUrl.isEmpty()) {
		const int anchorStart = formatted.indexOf(QStringLiteral("<a href='{{youtubeFeaturesUrl}}'"));
		const int contentStart = anchorStart < 0 ? -1 : formatted.indexOf(QLatin1Char('>'), anchorStart);
		const int anchorEnd = contentStart < 0 ? -1 : formatted.indexOf(QStringLiteral("</a>"), contentStart);
		if (anchorEnd >= 0) {
			formatted.remove(anchorEnd, 4);
			formatted.remove(anchorStart, contentStart - anchorStart + 1);
		}
	}
	formatted.replace(QStringLiteral("{{youtubeFeaturesUrl}}"), featuresUrl.toHtmlEscaped());
	return formatted;
}

YoutubeErrorHandle::Button YoutubeErrorHandle::parseButtons(const QJsonObject &error)
{
	Button result;
	const QJsonDocument document = QJsonDocument::fromJson(error.value(QStringLiteral("buttons")).toString().toUtf8());
	if (!document.isArray()) {
		result.btns.insert(QDialogButtonBox::Ok, QStringLiteral("OK"));
		result.defaultBtn = QDialogButtonBox::Ok;
		return result;
	}

	for (const auto &value : document.array()) {
		const QJsonObject buttonObject = value.toObject();
		const auto button = dialogButtonFromString(buttonObject.value(QStringLiteral("button")).toString());
		if (button == QDialogButtonBox::NoButton)
			continue;

		const QString action = formatText(buttonObject.value(QStringLiteral("action")).toString());
		if (action.startsWith(QStringLiteral("open.")) && !pls::platform_url::isHttps(QUrl(action.mid(5), QUrl::StrictMode)))
			continue;

		const QString text = buttonObject.value(QStringLiteral("tr")).toString().isEmpty() ? dialogButtonText(button) : buttonObject.value(QStringLiteral("tr")).toString();
		result.btns.insert(button, text);
		result.act.insert(button, action);
	}

	const auto defaultButton = dialogButtonFromString(error.value(QStringLiteral("defaultBtn")).toString());
	if (defaultButton != QDialogButtonBox::NoButton && result.btns.contains(defaultButton))
		result.defaultBtn = defaultButton;
	else if (!result.btns.isEmpty())
		result.defaultBtn = result.btns.constBegin().key();
	else {
		result.btns.insert(QDialogButtonBox::Ok, QStringLiteral("OK"));
		result.defaultBtn = QDialogButtonBox::Ok;
	}

	return result;
}

YoutubeErrorHandle::InfoResult YoutubeErrorHandle::makeInfoResult(const QJsonObject &error)
{
	InfoResult result;
	result.success = false;
	result.isTokenExpired = error.value(QStringLiteral("errorType")).toString() == QStringLiteral("TokenExpired");
	result.errorMessage = error.value(QStringLiteral("msgKey")).toString();
	if (result.errorMessage.isEmpty())
		result.errorMessage = error.value(QStringLiteral("msgText")).toString();
	result.errorMessage = formatText(result.errorMessage);
	result.btn = parseButtons(error);
	for (auto it = result.btn.btns.begin(); it != result.btn.btns.end(); ++it)
		it.value() = formatText(it.value());
	return result;
}

bool YoutubeErrorHandle::matchesApi(const QJsonObject &api, const PLSYoutubeApiError &apiError)
{
	if (api.isEmpty())
		return false;

	for (auto it = api.constBegin(); it != api.constEnd(); ++it) {
		if (it.key() == QStringLiteral("reason")) {
			if (jsonValueToString(it.value()) != apiError.reason)
				return false;
		} else if (it.key() == QStringLiteral("$statusCode")) {
			if (jsonValueToString(it.value()) != QString::number(apiError.statusCode))
				return false;
		} else {
			return false;
		}
	}

	return true;
}

YoutubeErrorHandle::InfoResult YoutubeErrorHandle::getAlertString(const NetworkData &netData, const QString &customErrName)
{
	if (netData.statusCode == PLSAPIYoutube::BroadcastInfoPreparingError)
		return getAlertStringByCustomName(PLSErrCustomKey_BroadcastInfoPreparing);

	if (isNetworkError(netData)) {
		InfoResult result;
		result.success = false;
		result.errorMessage = formatText(QStringLiteral("Common.Network.Error"));
		return result;
	}

	auto &handle = instance();
	const auto apiError = PLSAPIYoutube::parseApiError(netData.statusCode, netData.errData, netData.netError);
	for (const auto &root : handle.m_roots) {
		const QJsonObject rootObject = root.toObject();
		const QJsonObject api = rootObject.value(QStringLiteral("api")).toObject();
		if (matchesApi(api, apiError))
			return makeInfoResult(rootObject.value(QStringLiteral("err")).toObject());
	}

	return getAlertStringByCustomName(customErrName);
}

YoutubeErrorHandle::InfoResult YoutubeErrorHandle::getAlertStringByCustomName(const QString &customErrName)
{
	auto &handle = instance();
	Q_UNUSED(handle)

	InfoResult result;
	result.success = false;

	if (customErrName == PLSErrCustomKey_LoadLiveInfoFailed)
		result.errorMessage = QStringLiteral("Live.Check.LiveInfo.Refresh.Failed");
	else if (customErrName == PLSErrCustomKey_StartLiveFailed_Single)
		result.errorMessage = QStringLiteral("Live.Check.LiveInfo.Create.Failed.SingleChannel");
	else if (customErrName == PLSErrCustomKey_StartLiveFailed_Multi)
		result.errorMessage = QStringLiteral("Live.Check.LiveInfo.Create.Failed.MultiChannel");
	else if (customErrName == PLSErrCustomKey_StartRehearsalFailed)
		result.errorMessage = QStringLiteral("LiveInfo.NaverTV.SaveLiveInfo.Fail.Rehearsal.Alert");
	else if (customErrName == PLSErrCustomKey_UpdateLiveInfoFailed)
		result.errorMessage = QStringLiteral("Live.Check.LiveInfo.Update.Error.Failed");
	else if (customErrName == PLSErrCustomKey_UploadImageFailed)
		result.errorMessage = QStringLiteral("LiveInfo.live.error.set_photo_error");
	else if (customErrName == PLSErrCustomKey_BroadcastInfoPreparing) {
		result.isBroadcastInfoPreparing = true;
		result.errorMessage = QStringLiteral("LiveInfo.BroadcastInfo.Preparing");
	} else
		result.errorMessage = QStringLiteral("Common.Unknown.Error");

	result.errorMessage = formatText(result.errorMessage);

	return result;
}

YoutubeErrorHandle::InfoResult YoutubeErrorHandle::getAlertStringByPrismCode(const QString &errorName, const QString &customErrName)
{
	auto &handle = instance();
	for (const auto &root : handle.m_roots) {
		const QJsonObject rootObject = root.toObject();
		const QJsonObject error = rootObject.value(QStringLiteral("err")).toObject();
		if (error.value(QStringLiteral("prismName")).toString() == errorName)
			return makeInfoResult(error);
	}

	return getAlertStringByCustomName(customErrName);
}

QDialogButtonBox::StandardButton YoutubeErrorHandle::showAlert(const InfoResult &info, QWidget *showParent)
{
	pls_check_app_exiting(QDialogButtonBox::NoButton);
	if (info.success || info.errorMessage.isEmpty())
		return QDialogButtonBox::NoButton;

	QWidget *parent = showParent ? showParent : static_cast<QWidget *>(obs_frontend_get_main_window());
	const auto clicked = pls_alert_view(parent, trText("Alert.Title"), info.errorMessage, info.btn.btns, info.btn.defaultBtn.value());

	const QString action = info.btn.act.value(clicked);
	if (action.startsWith(QStringLiteral("open.")) && pls::platform_url::isHttps(QUrl(action.mid(5), QUrl::StrictMode))) {
		QDesktopServices::openUrl(QUrl(action.mid(5), QUrl::StrictMode));
	}

	return clicked;
}
