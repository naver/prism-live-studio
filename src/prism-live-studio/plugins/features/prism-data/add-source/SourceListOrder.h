/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <string>
#include <vector>

enum class SourceListEntryKind {
	Item,
	PrismHeader,
	ObsHeader,
};

struct SourceListEntry {
	SourceListEntryKind kind;
	std::string id; // only meaningful when kind == SourceListEntryKind::Item
};

std::vector<SourceListEntry> ComputeSourceListOrder(const std::vector<std::string> &originalIds, const std::string &recentId);
