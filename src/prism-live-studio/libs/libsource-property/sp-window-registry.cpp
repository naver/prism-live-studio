/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "sp-window-registry.hpp"

#include <InstanceManager.h>
#include <pls-property-dialog.h>

SPWindowRegistry &SPWindowRegistry::instance()
{
	static SPWindowRegistry registry;
	return registry;
}

void SPWindowRegistry::registerWindow(const QString &key, Factory factory, std::optional<pls::SideBarButtonIndex> sidebarButton)
{
	if (key.isEmpty() || !factory)
		return;
	m_entries.insert(key, Entry{std::move(factory), sidebarButton});
}

void SPWindowRegistry::attach(ISPExclusiveWindow *window)
{
	if (window && !m_windows.contains(window))
		m_windows.append(window);
}

void SPWindowRegistry::detach(ISPExclusiveWindow *window)
{
	m_windows.removeAll(window);
}

void SPWindowRegistry::notifyVisibilityChanged(ISPExclusiveWindow *window, bool visible)
{
	if (!window)
		return;

	// The window knows its own identity; find which registered key it answers to so the right
	// sidebar button follows it.
	for (auto it = m_entries.constBegin(); it != m_entries.constEnd(); ++it) {
		if (window->matchesKey(it.key())) {
			setSidebarChecked(it.key(), visible);
			return;
		}
	}
}

bool SPWindowRegistry::hasVisibleForKey(const QString &key) const
{
	for (ISPExclusiveWindow *window : m_windows) {
		if (window && window->isWindowVisible() && window->matchesKey(key))
			return true;
	}
	return false;
}

bool SPWindowRegistry::closeForKey(const QString &key)
{
	// requestCloseWindow() can run a nested event loop that mutates m_windows.
	const QVector<ISPExclusiveWindow *> windows = m_windows;
	for (ISPExclusiveWindow *window : windows) {
		if (!m_windows.contains(window)) // detached while we were closing an earlier one
			continue;
		if (!window->isWindowVisible() || !window->matchesKey(key))
			continue;
		if (!window->requestCloseWindow())
			return false;
	}
	return true;
}

bool SPWindowRegistry::closeAllExcept(ISPExclusiveWindow *except)
{
	const QVector<ISPExclusiveWindow *> windows = m_windows;
	for (ISPExclusiveWindow *window : windows) {
		if (window == except)
			continue;
		if (!m_windows.contains(window))
			continue;
		if (!window->isWindowVisible())
			continue;
		if (!window->participatesInMutualExclusion())
			continue;
		if (!window->requestCloseWindow())
			return false;
	}
	return true;
}

void SPWindowRegistry::setSidebarChecked(const QString &key, bool checked) const
{
	const auto entry = m_entries.constFind(key);
	if (entry == m_entries.constEnd() || !entry->sidebarButton)
		return;
	if (auto sideBar = pls_query_instance<pls::ISideBar>(pls::IID::SideBar))
		sideBar->setChecked(*entry->sidebarButton, checked);
}

bool SPWindowRegistry::showExclusively(ISPExclusiveWindow *window)
{
	if (!window)
		return false;
	if (!window->participatesInMutualExclusion()) {
		window->showWindow();
		return true;
	}
	if (!closeAllExcept(window))
		return false;
	window->showWindow();
	return true;
}

ISPExclusiveWindow *SPWindowRegistry::openForKey(const QString &key, obs_source_t *source)
{
	const auto entry = m_entries.constFind(key);
	if (entry == m_entries.constEnd() || !entry->factory)
		return nullptr;

	ISPExclusiveWindow *window = entry->factory(source);
	if (!window)
		return nullptr;

	// The target decides whether opening it should close the OBS-owned property window. Build the
	// target first so a per-open window can dispose of itself when that policy refuses the open.
	if (window->closeObsPropertyWindowOnOpen()) {
		bool obsWindowsClosed = true;
		pls_close_obs_property_dialog(&obsWindowsClosed);
		if (!obsWindowsClosed) {
			window->discardUnshownWindow();
			return nullptr;
		}
	}

	// A participant that declines here must leave the newly created window unshown rather than
	// half-open.
	if (!showExclusively(window)) {
		window->discardUnshownWindow();
		return nullptr;
	}
	return window;
}

void SPWindowRegistry::toggleFromSidebar(const QString &key, bool checked)
{
	// A checkable QToolButton has already flipped by the time this runs, so every path that ends
	// without a visibility change has to put it back -- notifyVisibilityChanged() only fires when
	// a window actually shows or hides.
	if (!checked) {
		// Closing can raise a modal unsaved-changes prompt while the panel is still open
		//. Re-assert checked first so the sidebar keeps showing "open" for the
		// duration; if the user cancels, the panel stays open and the button stays right. The
		// hasVisibleForKey guard avoids latching the button on when nothing is open.
		if (hasVisibleForKey(key))
			setSidebarChecked(key, true);
		closeForKey(key);
		return;
	}

	// Source-less on purpose: a panel opened from the sidebar picks its own default target.
	if (!openForKey(key, nullptr))
		setSidebarChecked(key, false);
}
