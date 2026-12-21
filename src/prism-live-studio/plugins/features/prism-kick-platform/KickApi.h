/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <functional>
#include <QHash>
#include <QList>
#include <QJsonObject>
#include <QObject>
#include <libhttp-client.h>

struct KickApiError {
	int status = 0;
	QNetworkReply::NetworkError networkError = QNetworkReply::NoError;
	QString operation;
	QString message;
};

struct KickCategory {
	QString id;
	QString name;
	QString thumbnailUrl;
};

class KickApi final : public QObject {
	Q_OBJECT
public:
	using JsonCallback = std::function<void(const QJsonObject &)>;
	using ErrorCallback = std::function<void(const KickApiError &)>;
	explicit KickApi(QObject *parent = nullptr);
	~KickApi() override;
	void exchangeCode(const QString &code, const QString &verifier, JsonCallback ok, ErrorCallback failed);
	void refreshToken(const QString &token, JsonCallback ok, ErrorCallback failed);
	void users(const QString &token, JsonCallback ok, ErrorCallback failed);
	void channels(const QString &token, const QString &userId, JsonCallback ok, ErrorCallback failed);
	void categories(const QString &token, const QString &query, JsonCallback ok, ErrorCallback failed);
	void updateChannel(const QString &token, const QString &title, const QString &categoryId, JsonCallback ok, ErrorCallback failed);
	void abortAll();

private:
	void requestToken(const QByteArray &grant, const QString &operation, JsonCallback ok, ErrorCallback failed);
	void request(pls::http::Request request, const QString &operation, JsonCallback ok, ErrorCallback failed);
	QHash<quint64, pls::http::Request> m_requests;
	quint64 m_nextId = 0;
};
