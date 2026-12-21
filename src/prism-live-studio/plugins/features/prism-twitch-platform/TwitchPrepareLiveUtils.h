/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PRISM_TWITCH_PREPARE_LIVE_UTILS_H
#define PRISM_TWITCH_PREPARE_LIVE_UTILS_H

#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStringList>
#include <QUrl>

namespace twitch_prepare_live {

inline QString normalizeStreamServer(QString server)
{
	server = server.trimmed();
	static const QRegularExpression streamKeySuffix(QStringLiteral("/?\\{stream_key\\}/?$"),
							QRegularExpression::CaseInsensitiveOption);
	server.remove(streamKeySuffix);
	if (server.contains(QStringLiteral("{stream_key}"), Qt::CaseInsensitive))
		return {};

	const QUrl url(server, QUrl::StrictMode);
	const QString scheme = url.scheme().toLower();
	if (!url.isValid() || url.host().isEmpty() ||
	    (scheme != QStringLiteral("rtmp") && scheme != QStringLiteral("rtmps"))) {
		return {};
	}
	return server;
}

inline QString streamKey(const QJsonObject &response)
{
	const QJsonArray data = response.value(QStringLiteral("data")).toArray();
	return data.isEmpty() ? QString()
			      : data.first().toObject().value(QStringLiteral("stream_key")).toString();
}

inline QString ingestStreamServer(const QJsonObject &response)
{
	const QJsonArray ingests = response.value(QStringLiteral("ingests")).toArray();
	const QString urlTemplate =
		ingests.isEmpty()
			? QString()
			: ingests.first().toObject().value(QStringLiteral("url_template")).toString();
	return normalizeStreamServer(urlTemplate);
}

inline QString firstRealStreamServer(const QStringList &servers)
{
	for (const QString &server : servers) {
		const QString candidate = server.trimmed();
		if (candidate.compare(QStringLiteral("auto"), Qt::CaseInsensitive) == 0)
			continue;
		const QString normalized = normalizeStreamServer(candidate);
		if (!normalized.isEmpty())
			return normalized;
	}
	return {};
}

class GenerationGate {
public:
	quint64 begin()
	{
		advance();
		m_active = true;
		return m_generation;
	}

	void invalidate()
	{
		advance();
		m_active = false;
	}

	bool isCurrent(quint64 generation) const
	{
		return m_active && generation == m_generation;
	}

	bool tryComplete(quint64 generation)
	{
		if (!isCurrent(generation))
			return false;
		m_active = false;
		return true;
	}

private:
	void advance()
	{
		if (++m_generation == 0)
			++m_generation;
	}

	quint64 m_generation = 0;
	bool m_active = false;
};

} // namespace twitch_prepare_live

#endif // PRISM_TWITCH_PREPARE_LIVE_UTILS_H
