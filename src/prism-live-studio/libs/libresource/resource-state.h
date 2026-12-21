/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include "libresource.h"

#include <optional>
#include <vector>

namespace pls::rsm::detail {

inline constexpr int kResourceTypeFormatVersion = 1;

inline std::optional<ResourceType> resourceTypeFromPersistedValue(int value, int formatVersion)
{
	if (formatVersion < kResourceTypeFormatVersion) {
		if (value == 0)
			return ResourceType::Resource;
		if (value == 1)
			return ResourceType::Thumbnail;
		return std::nullopt;
	}

	const auto resourceType = static_cast<ResourceType>(static_cast<quint32>(value));
	return isAtomicResourceType(resourceType) ? std::optional<ResourceType>(resourceType) : std::nullopt;
}

inline State aggregateResourceStates(const std::vector<State> &states)
{
	if (states.empty())
		return State::Ok;

	bool anyOk = false;
	bool anyFailed = false;
	bool anyPartialFailed = false;
	for (const auto state : states) {
		if (state == State::Downloading)
			return State::Downloading;
		if (state == State::Ok)
			anyOk = true;
		else if (state == State::PartialFailed)
			anyPartialFailed = true;
		else
			anyFailed = true;
	}
	if (anyPartialFailed || (anyOk && anyFailed))
		return State::PartialFailed;
	return anyOk ? State::Ok : State::Failed;
}

} // namespace pls::rsm::detail
