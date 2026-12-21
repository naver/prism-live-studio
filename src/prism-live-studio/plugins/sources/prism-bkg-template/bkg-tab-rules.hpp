/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

// Which tabs the picker shows, and in which order. Kept free of OBS/Qt/libresource (the group
// list is injected) so the rule can be checked at compile time, like bkg-resource-rules.hpp and
// bkg-presentation-rules.hpp.
//
// The rule it encodes: RECENT first, then every non-custom group the category carries -- in the
// order the server json declared them -- then MY last. Nothing about PRISM or FREE is baked in:
// a group the server adds later becomes a tab on its own, and a group it drops loses its tab.
// RECENT and MY stay local: RECENT is the used-item record and MY is this plugin's own custom
// group, neither of which the server can supply, so a server group claiming either id is skipped
// rather than fighting the local tab for the same page.

#include <string_view>

namespace bkg {

enum class tab_kind_t {
	Recent, // used-item record (getUsedItems), always first
	Server, // one non-custom group from the category json
	My,     // local imports (custom group), always last
};

constexpr std::string_view kRecentGroupId = "RECENT";
constexpr std::string_view kMyGroupId = "MY";

// One candidate group as the category reports it.
struct group_desc_t {
	std::string_view groupId;
	bool isCustom = false;
};

// Whether a category group becomes a tab of its own. Custom groups are local (MY and anything
// libresource restored from customGroups.json) and the two reserved ids already have a fixed tab.
constexpr bool is_server_tab_group(const group_desc_t &group)
{
	if (group.isCustom || group.groupId.empty()) {
		return false;
	}
	return group.groupId != kRecentGroupId && group.groupId != kMyGroupId;
}

static_assert(is_server_tab_group({"PRISM", false}));
static_assert(is_server_tab_group({"FREE", false}));
static_assert(is_server_tab_group({"A", false})); // a group the server adds later
static_assert(!is_server_tab_group({"MY", true}));
static_assert(!is_server_tab_group({"MY", false}));     // a server group must not shadow the MY tab
static_assert(!is_server_tab_group({"RECENT", false})); // ... nor the RECENT tab
static_assert(!is_server_tab_group({"", false}));

}
