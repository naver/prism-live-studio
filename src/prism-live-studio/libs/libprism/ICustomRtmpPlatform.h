/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef ICUSTOMRTMPPLATFORM_H
#define ICUSTOMRTMPPLATFORM_H

#include "ILivePlatform.h"

namespace pls {
using PlatformOperationError = pls::PlatformLoginError;

class ICustomRtmpPlatform : public ILivePlatform {
public:
	~ICustomRtmpPlatform() override = default;

	inline static const QString INSTAGRAM_CHANNEL_NAME = QStringLiteral("Instagram");

	virtual QString channelName(const ILiveChannelPtr &channel) const = 0;
	virtual void addCustomChannel(const QJsonObject &raw, QWidget *parent, std::function<void()> &&started, std::function<void()> &&ok, std::function<void(PlatformOperationError)> &&failed) = 0;
	virtual void editCustomChannel(const QString &channelId, QWidget *parent, std::function<void()> &&started, std::function<void()> &&ok,
				       std::function<void(PlatformOperationError)> &&failed) = 0;
	virtual void removeCustomChannel(const QString &channelId, QWidget *parent, std::function<void()> &&started, std::function<void()> &&ok,
					 std::function<void(PlatformOperationError)> &&failed) = 0;
};
using ICustomRtmpPlatformPtr = std::shared_ptr<ICustomRtmpPlatform>;
} // namespace pls

#endif // ICUSTOMRTMPPLATFORM_H
