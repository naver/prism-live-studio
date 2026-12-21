/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include "source-property-export.h"
#include "sp-exclusive-window.hpp"

#include <ISideBar.h>

#include <QHash>
#include <QString>
#include <QVector>

#include <functional>
#include <optional>

// The single place PRISM's "one panel at a time" rule lives.
//
// It used to be spread across PLSSourcePropertyDialog's statics (s_instances, s_factories,
// s_sidebarButtons, showExclusively, closeAllExcept, openSidebarProperty), which meant a view had
// to inherit that dialog to take part. PRISM Lens's panel needs the same behaviour without being
// a source property dialog, so the rule moved here and works against ISPExclusiveWindow instead.
//
// The two ways a panel opens share one code path on purpose:
//   openForKey(key, source)  -- "open the panel for this source" (double-click, plugin API)
//   toggleFromSidebar(key)   -- the sidebar tool button, which opens source-less
// They differ only in the argument handed to the factory, which is exactly how the old
// createForSource()/openSidebarProperty() pair already worked.
//
// Threading: UI thread only. Nothing here locks, and requestCloseWindow() can run nested event
// loops, so a background caller would corrupt the participant list.
class LIBSOURCE_PROPERTY_API SPWindowRegistry {
public:
	static SPWindowRegistry &instance();

	// Builds (or returns) the window for `key`. `source` is null when opening from the sidebar,
	// where the panel is expected to pick its own default target. Returning null means "cannot
	// open", which the caller reports rather than papering over.
	using Factory = std::function<ISPExclusiveWindow *(obs_source_t *source)>;

	// Call once per window type, before any open. `sidebarButton` is only needed by types that
	// have a sidebar tool button; without it the checked-state sync is simply skipped.
	void registerWindow(const QString &key, Factory factory, std::optional<pls::SideBarButtonIndex> sidebarButton = std::nullopt);

	// Live participants. Attach on construction, detach on destruction -- the registry holds raw
	// pointers because ISPExclusiveWindow is not a QObject, so a missed detach dangles.
	void attach(ISPExclusiveWindow *window);
	void detach(ISPExclusiveWindow *window);

	// Drives the sidebar button's checked state from the window's actual visibility, so a window
	// that closes by any route (X, Esc, collection unload) leaves the button correct. Call from
	// whatever visibility signal the window already has.
	void notifyVisibilityChanged(ISPExclusiveWindow *window, bool visible);

	// Closes every other participating participant, then shows this one. False (nothing shown)
	// when one of them declined. Does not touch the OBS-owned property window -- callers
	// re-showing a window they already hold use this; openForKey() is the full open path.
	bool showExclusively(ISPExclusiveWindow *window);

	// Applies the target's OBS-property-window policy, then closes every other participating
	// participant and shows this one. Any refusal along the way aborts and returns null without
	// having shown anything.
	ISPExclusiveWindow *openForKey(const QString &key, obs_source_t *source);

	// The sidebar tool button's entire click handler. Adds the checkable-button state handling
	// that openForKey() has no business knowing about.
	void toggleFromSidebar(const QString &key, bool checked);

	// Whether a visible participant answers to `key`.
	bool hasVisibleForKey(const QString &key) const;

	// Closes every participant answering to `key`. False when one of them declined.
	bool closeForKey(const QString &key);

	// Closes every participating participant except `except` (pass null to close all). False when
	// one of them declined. Iterates a copy: requestCloseWindow() runs nested event loops that can
	// add or remove participants.
	bool closeAllExcept(ISPExclusiveWindow *except);

private:
	SPWindowRegistry() = default;

	void setSidebarChecked(const QString &key, bool checked) const;

	struct Entry {
		Factory factory;
		std::optional<pls::SideBarButtonIndex> sidebarButton;
	};

	QHash<QString, Entry> m_entries;
	QVector<ISPExclusiveWindow *> m_windows;
};
