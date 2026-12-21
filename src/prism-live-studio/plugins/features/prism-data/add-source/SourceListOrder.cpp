/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "SourceListOrder.h"
#include "pls-source.h"

std::vector<SourceListEntry> ComputeSourceListOrder(const std::vector<std::string> &originalIds, const std::string &recentId)
{
	bool hasRecent = false;
	std::vector<std::string> rest;
	rest.reserve(originalIds.size());

	std::vector<std::string> prismIds;

	for (const std::string &id : originalIds) {
		if (!hasRecent && id == recentId) {
			hasRecent = true;
			continue;
		}
		if (pls_is_from_prism_module(id.c_str())) {
			prismIds.push_back(id);
			continue;
		}
		rest.push_back(id);
	}

	std::vector<SourceListEntry> result;

	if (prismIds.empty()) { // No PRISM sources present in the list: leave the original order untouched.
		result.reserve(originalIds.size());
		for (const std::string &id : originalIds) {
			result.push_back({SourceListEntryKind::Item, id});
		}
		return result;
	}

	result.reserve(originalIds.size() + 2); // 2: two header title

	if (hasRecent) {
		result.push_back({SourceListEntryKind::Item, recentId});
	}

	result.push_back({SourceListEntryKind::PrismHeader, std::string()});
	for (const std::string &id : prismIds) {
		result.push_back({SourceListEntryKind::Item, id});
	}

	if (!rest.empty()) {
		result.push_back({SourceListEntryKind::ObsHeader, std::string()});
		for (const std::string &id : rest) {
			result.push_back({SourceListEntryKind::Item, id});
		}
	}

	return result;
}
