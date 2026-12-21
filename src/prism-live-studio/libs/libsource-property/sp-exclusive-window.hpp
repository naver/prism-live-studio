/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include "source-property-export.h"

#include <QString>

struct obs_source;
typedef struct obs_source obs_source_t;

// A window that participates in PRISM's "only one of these is open at a time" rule, plus the
// sidebar toggle behaviour that goes with it (see sp-window-registry.hpp).
//
// Deliberately not tied to PLSSourcePropertyDialog: PRISM Lens's panel wants the same
// mutual exclusion, sidebar checked-state sync and "close the OBS-owned property window first"
// handling, but it is a plain QDialog rather than a source property dialog. Implement this
// alongside whatever QWidget the window already is -- the same multiple-inheritance shape
// PLSSourcePropertyDialog already uses for ISPSourceBindHost.
class LIBSOURCE_PROPERTY_API ISPExclusiveWindow {
public:
	virtual ~ISPExclusiveWindow() = default;

	// Whether this window is the one a given registry key refers to. A predicate rather than a
	// "return your key" getter because a property dialog's identity moves: it answers to the id
	// of the source it is bound to, and also to the type it was primed with while no source is
	// bound yet. Both have to match or a toggle-off can miss the window it meant to close.
	virtual bool matchesKey(const QString &key) const = 0;

	virtual bool isWindowVisible() const = 0;

	// Whether opening this window should close the OBS-owned property window first. The default
	// preserves the existing source-property behavior; non-property panels can opt out.
	virtual bool closeObsPropertyWindowOnOpen() const { return true; }

	// Whether this window participates in PRISM's mutual-exclusion group. The default preserves
	// the existing one-panel-at-a-time behavior; independent panels can opt out.
	virtual bool participatesInMutualExclusion() const { return true; }

	// Ask the window to close. Returning false means the user declined -- a property dialog's
	// unsaved-changes prompt was cancelled -- and the caller must abandon whatever it was doing,
	// including a pending open of a different window.
	//
	// May run a nested event loop. Anything iterating live windows must therefore iterate a copy
	// and re-check liveness, because this can create or destroy participants.
	virtual bool requestCloseWindow() = 0;

	// show + raise + activate. Called only after every other participant has agreed to close.
	virtual void showWindow() = 0;

	// An open was abandoned after the factory built this window but before it could be shown --
	// another participant refused to close. A window created per open must dispose of itself
	// here or it leaks unshown; the default suits windows that are created once and reused.
	virtual void discardUnshownWindow() {}
};
