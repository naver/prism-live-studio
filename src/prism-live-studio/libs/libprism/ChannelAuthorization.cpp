/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "ChannelAuthorization.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHostAddress>
#include <QLabel>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <memory>
#include <utility>

namespace pls {
QUrl channelAuthorizationRedirect()
{
	QUrl redirect;
	redirect.setScheme(QStringLiteral("http"));
	redirect.setHost(QHostAddress(QHostAddress::LocalHost).toString());
	redirect.setPort(18637);
	redirect.setPath(QStringLiteral("/oauth/callback"));
	return redirect;
}

QDialog *authorizeChannel(QWidget *parent, const QUrl &authorizationUrl, const QString &clientId, const QString &scope, QUrlQuery parameters,
		      std::function<void(const ChannelAuthorizationResult &)> completed, ChannelAuthorizationState stateMode)
{
	if (!completed)
		return nullptr;

	const QString state = QUuid::createUuid().toString(QUuid::WithoutBraces);
	QUrl redirect = channelAuthorizationRedirect();
	// BAND registers redirect domains and only documents the authorization code in its response.
	// A fresh callback path binds that response to this browser session.
	if (stateMode == ChannelAuthorizationState::RedirectPath)
		redirect.setPath(redirect.path() + QLatin1Char('/') + state);
	if (clientId.isEmpty() || !authorizationUrl.isValid() || authorizationUrl.scheme() != QStringLiteral("https") || authorizationUrl.host().isEmpty()) {
		completed({false, false, {}, {}, QObject::tr("Configure the platform OAuth client before connecting a channel.")});
		return nullptr;
	}

	auto *dialog = new QDialog(parent);
	dialog->setAttribute(Qt::WA_DeleteOnClose);
	dialog->setWindowTitle(QObject::tr("Connect channel"));
	auto *layout = new QVBoxLayout(dialog);
	layout->addWidget(new QLabel(QObject::tr("Complete authorization in your browser."), dialog));
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, dialog);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);

	auto *server = new QTcpServer(dialog);
	if (!server->listen(QHostAddress::LocalHost, static_cast<quint16>(redirect.port()))) {
		dialog->deleteLater();
		completed({false, false, {}, {}, QObject::tr("The local authorization callback port is unavailable.")});
		return nullptr;
	}

	auto result = std::make_shared<ChannelAuthorizationResult>();
	auto completion = std::make_shared<decltype(completed)>(std::move(completed));
	const auto finish = [result, completion](bool rejected) {
		if (auto done = std::exchange(*completion, {})) {
			if (rejected && result->errorMessage.isEmpty())
				result->canceled = true;
			done(*result);
		}
	};
	QObject::connect(dialog, &QDialog::finished, dialog, [server, finish](int status) {
		server->close();
		finish(status == QDialog::Rejected);
	});
	QObject::connect(dialog, &QObject::destroyed, [server = QPointer<QTcpServer>(server), finish] {
		if (server)
			server->close();
		finish(true);
	});

	QObject::connect(server, &QTcpServer::newConnection, dialog, [server, dialog, state, stateMode, redirect, result] {
		while (auto *socket = server->nextPendingConnection()) {
			constexpr qint64 maxRequest = 8192;
			socket->setReadBufferSize(maxRequest);
			QTimer::singleShot(10000, socket, &QTcpSocket::abort);
			QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
			const auto readRequest = [socket, dialog, state, stateMode, redirect, result] {
				if (!socket->canReadLine()) {
					if (socket->bytesAvailable() >= 8192)
						socket->abort();
					return;
				}
				const auto line = socket->readLine().trimmed().split(' ');
				const QUrl target = line.size() == 3 ? QUrl::fromEncoded(line.at(1), QUrl::StrictMode) : QUrl();
				const QUrlQuery query(target);
				const auto states = query.allQueryItemValues(QStringLiteral("state"));
				const bool stateValid = states == QStringList{state} || (stateMode == ChannelAuthorizationState::RedirectPath && states.isEmpty());
				if (line.value(0) != "GET" || !target.isRelative() || target.hasFragment() || !target.host().isEmpty() || target.path() != redirect.path() ||
				    !stateValid) {
					socket->write("HTTP/1.1 400 Bad Request\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
					socket->disconnectFromHost();
					return;
				}
				const auto codes = query.allQueryItemValues(QStringLiteral("code"), QUrl::FullyDecoded);
				result->success = codes.size() == 1 && !codes.front().isEmpty() && !query.hasQueryItem(QStringLiteral("error"));
				result->code = result->success ? codes.front() : QString();
				result->redirectUri = redirect.toString();
				result->canceled = codes.isEmpty() && query.allQueryItemValues(QStringLiteral("error")) == QStringList{QStringLiteral("access_denied")};
				if (!result->success && !result->canceled)
					result->errorMessage = QObject::tr("The platform did not authorize this channel.");
				// The dialog closes now. Let the socket flush the browser response independently.
				QObject::disconnect(socket, &QTcpSocket::readyRead, dialog, nullptr);
				socket->setParent(QCoreApplication::instance());
				socket->write("HTTP/1.1 200 OK\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Type: text/plain\r\n\r\nReturn to the application.");
				socket->disconnectFromHost();
				dialog->accept();
			};
			QObject::connect(socket, &QTcpSocket::readyRead, dialog, readRequest);
			if (socket->bytesAvailable())
				readRequest();
		}
	});

	QUrl url = authorizationUrl;
	parameters.addQueryItem(QStringLiteral("client_id"), clientId);
	parameters.addQueryItem(QStringLiteral("response_type"), QStringLiteral("code"));
	if (!scope.isEmpty())
		parameters.addQueryItem(QStringLiteral("scope"), scope);
	parameters.addQueryItem(QStringLiteral("redirect_uri"), redirect.toString());
	parameters.addQueryItem(QStringLiteral("state"), state);
	url.setQuery(parameters);
	dialog->show();
	QTimer::singleShot(180000, dialog, [dialog, result] {
		result->errorMessage = QObject::tr("Channel authorization timed out.");
		dialog->reject();
	});
	if (!QDesktopServices::openUrl(url)) {
		result->errorMessage = QObject::tr("The browser could not be opened.");
		dialog->reject();
		return nullptr;
	}
	return dialog;
}
}
