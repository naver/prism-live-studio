/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QDialogButtonBox>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QMargins>
#include <QSize>
#include <QString>
#include <QWidget>
#include <obs-module.h>
#include <qnetworkreply.h>

#include <optional>

struct PLSYoutubeApiError;

// Looks up this module's own data/locale/*.ini via obs_module_text. Unlike QObject::tr()/QTStr(),
// which only resolve against the main app's global text lookup (see
// prism-info/PLSContactUsDialog.cpp for the same trText pattern used there).
inline QString trText(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

// Shared by PLSCropImage/PLSTakeCameraSnapshot/PLSLiveInfoYoutube: computes the client-area size
// that, once the window's current frame margins are added back, reproduces the old fixed window
// size (legacyWidth x legacyHeight). Pure computation -- callers apply it via setFixedSize().
inline QSize legacyWindowClientSize(int legacyWidth, int legacyHeight, const QMargins &frameMargins)
{
	const int clientWidth = qMax(1, legacyWidth - frameMargins.left() - frameMargins.right());
	const int clientHeight = qMax(1, legacyHeight - frameMargins.top() - frameMargins.bottom());
	return {clientWidth, clientHeight};
}

class YoutubeErrorHandle {
public:
	struct Button {
		QMap<QDialogButtonBox::StandardButton, QString> btns{};
		std::optional<QDialogButtonBox::StandardButton> defaultBtn = std::nullopt;
		QMap<QDialogButtonBox::StandardButton, QString> act{};
	};

	struct InfoResult {
		InfoResult()
		{
			const QString okText = trText("OK");
			btn.btns.insert(QDialogButtonBox::Ok, okText.isEmpty() ? QStringLiteral("OK") : okText);
			btn.defaultBtn = QDialogButtonBox::Ok;
		}
		bool success = true;
		bool isTokenExpired = false;
		bool isBroadcastInfoPreparing = false;
		QString errorMessage;
		Button btn;
	};

	struct NetworkData {
		int statusCode{0};
		QNetworkReply::NetworkError netError{QNetworkReply::NetworkError::NoError};
		QByteArray errData{};
	};
	static InfoResult getAlertString(const NetworkData &netData, const QString &customErrName);
	static InfoResult getAlertStringByCustomName(const QString &customErrName);
	static InfoResult getAlertStringByPrismCode(const QString &errorName, const QString &customErrName);

	static QDialogButtonBox::StandardButton showAlert(const InfoResult &netData, QWidget *showParent = nullptr);

private:
	YoutubeErrorHandle();
	YoutubeErrorHandle(const YoutubeErrorHandle &) = delete;
	YoutubeErrorHandle &operator=(const YoutubeErrorHandle &) = delete;

	static YoutubeErrorHandle &instance();
	static QString formatText(const QString &text);
	static bool matchesApi(const QJsonObject &api, const PLSYoutubeApiError &apiError);
	static InfoResult makeInfoResult(const QJsonObject &error);
	static Button parseButtons(const QJsonObject &error);

	QJsonArray m_roots{};
};
