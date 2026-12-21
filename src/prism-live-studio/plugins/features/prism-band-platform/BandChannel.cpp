/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "BandChannel.h"

#include "BandPlatform.h"

#include <QMessageBox>

#include <libutils-api.h>
#include <obs-frontend-api.h>
#include <obs-module.h>

BandChannel::BandChannel(std::weak_ptr<BandPlatform> platform, const pls::PlatformChannelData &data)
	: m_platform(std::move(platform)), m_id(data.id), m_name(data.name), m_shareUrl(data.raw.value(QStringLiteral("share_url")).toString())
{
}

pls::IID BandChannel::iid() const
{
	return pls::IID::LiveChannel;
}

QString BandChannel::id() const
{
	return m_id;
}

QString BandChannel::name() const
{
	return m_name;
}

pls::ILivePlatformPtr BandChannel::platform() const
{
	return m_platform.lock();
}

QString BandChannel::errorString() const
{
	return QString::fromUtf8(obs_module_text("Band.ManualRtmp"));
}

QList<pls::ChannelMenuAction> BandChannel::extraMenuActions() const
{
	const auto showInstructions = [] {
		QMessageBox::information(static_cast<QWidget *>(obs_frontend_get_main_window()), QStringLiteral("BAND"),
					 QString::fromUtf8(obs_module_text("Band.ManualRtmp.Instructions")));
	};
	return {{errorString(), showInstructions}};
}

void BandChannel::onPrepareLive(std::function<void(bool)> &&callback)
{
	if (callback)
		pls_async_call_mt([callback = std::move(callback)] { callback(false); });
}
