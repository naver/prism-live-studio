/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "KickChannel.h"
#include "KickPlatform.h"
#include "KickLiveInfo.h"
#include <QUrl>
#include <FrontendStreamingState.h>
#include <libprism.h>
#include <pls-net-url.hpp>

int KickChannel::titleLength(const QString &title)
{
	return title.toUcs4().size();
}

QString KickChannel::truncateTitle(const QString &title)
{
	const auto codePoints = title.toUcs4();
	return codePoints.size() <= kTitleMaxLength ? title : QString::fromUcs4(codePoints.constData(), kTitleMaxLength);
}

KickChannel::KickChannel(std::weak_ptr<KickPlatform> platform, pls::PlatformChannelData data)
	: m_platform(std::move(platform)), m_data(std::move(data)), m_title(truncateTitle(m_data.raw.value(QStringLiteral("stream_title")).toString()))
{
	const auto stream = m_data.raw.value(QStringLiteral("stream")).toObject();
	m_streamUrl = stream.value(QStringLiteral("url")).toString();
	// KICK stream keys expire or rotate; only use the key fetched for this live start.
}
bool KickChannel::isUsableCategory(const QString &categoryId, const QString &categoryName)
{
	bool validId = false;
	return categoryId.toInt(&validId) > 0 && validId && !categoryName.trimmed().isEmpty();
}
pls::ILivePlatformPtr KickChannel::platform() const
{
	return m_platform.lock();
}
PLSLiveInfo *KickChannel::createLiveInfo(QWidget *parent)
{
	return new KickLiveInfo(m_platform, m_data.id, parent);
}
bool KickChannel::validateLiveInfo() const
{
	return !m_title.trimmed().isEmpty() && titleLength(m_title) <= kTitleMaxLength && isUsableCategory(categoryId(), categoryName());
}
QString KickChannel::sharedUrl() const
{
	const QString slug = m_data.raw.value(QStringLiteral("slug")).toString();
	return pls::platform_url::expanded(CHANNEL_KICK_SHARE_URL, slug);
}
void KickChannel::onPrepareLive(std::function<void(bool)> &&callback)
{
	const auto p = m_platform.lock();
	if (!p) {
		if (callback)
			callback(false);
		return;
	}
	p->prepareChannel(m_data.id, [weak = weak_from_this(), callback = std::move(callback)](QString url, QString key) mutable {
		auto self = std::dynamic_pointer_cast<KickChannel>(weak.lock());
		const bool validStream = self && !url.isEmpty() && !key.isEmpty();
		if (validStream)
			self->setStream(url, key);
		pls_async_call_mt([callback = std::move(callback), success = validStream]() {
			if (callback)
				callback(success);
		});
	});
}
QString KickChannel::getStreamProtocol() const
{
	return QUrl(m_streamUrl).scheme().toUpper();
}
void KickChannel::onLiveEnded()
{
	m_streamUrl.clear();
	m_streamKey.clear();
}
bool KickChannel::isSupportedVideoCodec(const QString &codec) const
{
	return codec.compare(QStringLiteral("h264"), Qt::CaseInsensitive) == 0;
}
bool KickChannel::isSupportedAudioCodec(const QString &codec) const
{
	return codec.compare(QStringLiteral("aac"), Qt::CaseInsensitive) == 0;
}

QJsonObject KickChannel::getResumeStreamingParams() const
{
	return {{QStringLiteral("streamUrl"), m_streamUrl}, {QStringLiteral("streamKey"), m_streamKey}, {QStringLiteral("title"), m_title}};
}

bool KickChannel::setResumeStreamingParams(const QJsonObject &params)
{
	const QString url = params.value(QStringLiteral("streamUrl")).toString();
	const QString key = params.value(QStringLiteral("streamKey")).toString();
	if (url.isEmpty() || key.isEmpty())
		return false;
	m_streamUrl = url;
	m_streamKey = key;
	m_title = truncateTitle(params.value(QStringLiteral("title")).toString());
	return true;
}

void KickChannel::setTitle(const QString &title)
{
	m_title = truncateTitle(title);
	m_data.raw.insert(QStringLiteral("stream_title"), m_title);
}

QString KickChannel::categoryId() const
{
	return m_data.raw.value(QStringLiteral("category")).toObject().value(QStringLiteral("id")).toVariant().toString();
}

QString KickChannel::categoryName() const
{
	return m_data.raw.value(QStringLiteral("category")).toObject().value(QStringLiteral("name")).toString();
}

QString KickChannel::categoryThumbnailUrl() const
{
	return m_data.raw.value(QStringLiteral("category")).toObject().value(QStringLiteral("thumbnail")).toString();
}

void KickChannel::setLiveInfo(const QString &title, const QString &categoryId, const QString &categoryName, const QString &thumbnailUrl)
{
	setTitle(title);
	if (isUsableCategory(categoryId, categoryName)) {
		auto category = this->categoryId() == categoryId ? m_data.raw.value(QStringLiteral("category")).toObject() : QJsonObject{};
		category.insert(QStringLiteral("id"), categoryId.toInt());
		category.insert(QStringLiteral("name"), categoryName);
		if (!thumbnailUrl.isEmpty())
			category.insert(QStringLiteral("thumbnail"), thumbnailUrl);
		m_data.raw.insert(QStringLiteral("category"), category);
	}
}
