/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — PLSSourcePropertyDialog
 *
 * Reusable base for source property pages: common chrome (native title bar,
 * preview OBSQTDisplay, content placeholder, divider, Defaults/OK/Cancel) plus
 * the settings lifecycle — Ok keeps the live-applied settings; Cancel reverts to
 * the open-time snapshot; X/Esc prompts on unsaved changes; Defaults resets the
 * source then calls onRestoreDefaults().
 */

#pragma once

#include "source-property-export.h"
#include "sp-source-binder.hpp"   // ISPSourceBindHost (this dialog is a bind host)
#include "sp-window-registry.hpp" // ISPExclusiveWindow (this dialog is an exclusive window)

#include <CommonCSS.h>

#include <obs.hpp>
#include <obs-frontend-api.h>

#include <cstdint>
#include <string>

#include <QDialog>
#include <QHash>
#include <QPointer>
#include <QStringList>
#include <QVector>
#include <functional>
#include <optional>

#include <Enums.h> // pls::SideBarButtonIndex

namespace Ui {
class SourcePropertyDialog;
}
class OBSQTDisplay;
class QSplitter;

class LIBSOURCE_PROPERTY_API PLSSourcePropertyDialog : public QDialog, public ISPSourceBindHost, public ISPExclusiveWindow {
	Q_OBJECT
public:
	explicit PLSSourcePropertyDialog(obs_source_t *source, QWidget *parent = nullptr);
	~PLSSourcePropertyDialog() override;

	// ISPExclusiveWindow. Lets this dialog take part in the shared one-panel-at-a-time rule
	// alongside windows that are not property dialogs (PRISM Lens's panel).
	bool matchesKey(const QString &key) const override;
	bool isWindowVisible() const override { return isVisible(); }
	bool requestCloseWindow() override { return requestClose(); }
	void showWindow() override;
	// Created per open, so an abandoned open has to dispose of it or it leaks unshown.
	void discardUnshownWindow() override { deleteLater(); }

	void setContentWidget(QWidget *w);
	void setTitle(const QString &title);
	OBSQTDisplay *previewDisplay() const;
	// Draggable preview height; enabled by the constructor. Idempotent.
	void setPreviewResizable(bool on);
	void setPreviewFixedHeight(int height);
	// Cap on the preview fit scale; 0 (default) means unlimited. A value like
	// 1.0 keeps small sources at their native size in the preview instead of
	// being enlarged to fill it. Physical pixels (cx/cy of the draw callback).
	void setPreviewScaleLimit(float limit);
	void setAcceptEnabled(bool enabled);
	void setButtonTexts(const QString &defaultsText, const QString &cancelText, const QString &okText);

	// Empty-state guidance text (overrides the .ui English fallback).
	void setEmptyStateText(const QString &text);

	// Close flow over the live dialog registry (creation order); stops at the
	// first dialog the user declines to close. all_closed reports full success.
	static void notifyCloseAll(bool &all_closed);
	static void closeAllExcept(PLSSourcePropertyDialog *except, bool &all_closed);

	// Mutually-exclusive show: close every other shown dialog, then show target;
	// returns false (target not shown) if any refused to close. UI thread only.
	static bool showExclusively(PLSSourcePropertyDialog *target);

	// Per-source-type dialog factory, so the base can create dialogs without
	// depending on the concrete subclass (which lives in the owning plugin).
	using DialogFactory = std::function<PLSSourcePropertyDialog *(obs_source_t *source)>;

	// Register a type's factory (once, from obs_module_load). UI thread only.
	// sidebarButton: when set, openForSource() auto-syncs that button's checked
	// state with dialog visibility.
	static void registerFactory(const QString &sourceId, DialogFactory factory, std::optional<pls::SideBarButtonIndex> sidebarButton = std::nullopt);

	static PLSSourcePropertyDialog *createForSource(obs_source_t *source);

	// Open (or re-focus) the property page for source, enforcing single-page
	// display via showExclusively(). Returns the shown dialog or nullptr.
	static PLSSourcePropertyDialog *openForSource(obs_source_t *source);

	// The open dialog for source (matched by live pointer), or nullptr.
	static PLSSourcePropertyDialog *findForSource(obs_source_t *source);

	// Handler for a checkable sidebar button's onClicked(checked): unchecked
	// closes this type's page (re-checks if the user cancels the close); checked
	// asks the OBS-owned window to close first, then opens the page for the
	// topmost same-type source in the current scene, or the empty state if none exists.
	// Reverts the toggle on failure. UI thread only.
	static void openSidebarProperty(const char *sourceId, bool checked);

	// True if any shown dialog belongs to a source of the given type id.
	static bool hasVisibleForSourceId(const char *sourceId);
	// Close flow over shown dialogs of the given type id; false at the first the
	// user declines to close. UI thread only.
	static bool closeForSourceId(const char *sourceId);

signals:
	// Shown (true) / hidden (false) on non-spontaneous events only, so an owner
	// (e.g. a sidebar button) can track checked state; every close ends in hide().
	void visibilityChanged(bool visible);

protected:
	// Load the shared Components base, libsource-property styles and optional
	// subclass styles in one CommonCSS registration. UI thread only.
	void loadCommonCss(const pls::CssList &derivedCss = {});

	// UI thread only.

	obs_source_t *source() const { return m_source; }
	obs_data_t *oldSettings() const { return m_oldSettings; }
	// 0 == current settings match the open-time snapshot.
	int checkSettings() const;
	// Change detection for bind()'s prompt; override for a normalized
	// baseline so a no-op switch is not misreported as an edit.
	virtual bool hasUnsavedChanges() const { return checkSettings() != 0; }

	// Base-driven hooks:
	virtual void onRestoreDefaults() {}
	// Flush UI state the subclass only persists on accept. Runs on every accept
	// path: OK, source-switch Save, and X/Esc -> Save. On a source switch it runs
	// while the outgoing source is still bound, so it writes to the source the
	// user was editing.
	virtual void onAccept() {}
	// Veto an accept: return false to keep editing the current source, e.g. to
	// show a validation or paywall notice. Sees the current (about-to-persist)
	// settings. Default accepts. Runs on the same three accept paths as
	// onAccept(); the reverting paths (Cancel, Discard) are not vetoed, since
	// they roll back to the open-time snapshot anyway.
	virtual bool canAccept() { return true; }
	// Edited source switched (only from bind): baseline and preview
	// already follow `source` (== source()); refresh subclass UI from it here.
	virtual void onEditSourceChanged(obs_source_t *source) {}
	// Source-switch Discard while the outgoing source is still bound. Default
	// restores its settings; subclasses may also restore non-settings state.
	virtual void onSourceSwitchDiscard();

	// Preview-area page management. Index 0 is always the OBSQTDisplay preview
	// (added by the .ui); insertPreviewPage() appends w as the next page (index
	// 1, 2, ... in call order) and reparents it onto the page stack -- the same
	// parent previewDisplay() has. switchPreviewPage() switches the visible
	// page; no-op if index is out of range or already current.
	void insertPreviewPage(QWidget *w);
	void switchPreviewPage(int index);

	// ISPSourceBindHost — the switching mechanism itself lives in SPSourceBinder; these are
	// this dialog's policy answers to it. See sp-source-binder.hpp for the contract.
	//
	// Source/scene-follow confirmation. Collection unload only marks the dialog here;
	// OBS's CloseDialogs() performs its confirmation through reject(), like built-in sources.
	bool confirmSwitch(bool cancelable) override;
	void adoptBoundSource(obs_source_t *source) override;
	void releaseForCollectionUnload() override;
	// A property dialog dies with its scene collection.
	bool survivesCollectionSwitch() const override { return false; }

	void reject() override; // X / Esc: prompt when changed
	void showEvent(QShowEvent *e) override;
	void hideEvent(QHideEvent *e) override;

	// Re-take the change-detection / revert snapshot (m_oldSettings) from the source's
	// current settings. Call this when the subclass had to change settings for a
	// reason that is NOT a user edit and cannot be taken back — e.g. the selected preset was
	// deleted from a store shared with other sources, forcing this source onto the default
	// one. Afterwards X / Esc stops prompting and Cancel reverts to this state, which is what
	// "the old one is gone" has to mean: there is nothing left to restore it to. Never call it
	// to silence a prompt about edits the user could reasonably want to undo.
	void refreshOldSettings();

private:
	bool confirmChanges(bool cancelable, int *closeResult = nullptr);
	void finishClose(int result);
	void persistSourceSettings();
	static void DrawPreview(void *data, uint32_t cx, uint32_t cy);
	void onDefaultsClicked();
	void onOkClicked();
	void onCancelClicked();
	void onAddSourceClicked();

	int promptUnsavedChanges();
	// Save / Discard, no Cancel: used when the scene collection is being unloaded, where
	// the switch cannot be vetoed and nothing can be persisted afterwards.
	int promptKeepOrDiscard();

	void updateEmptyState(bool empty);

	// This dialog's standard close flow (X / Esc path); true if no longer shown.
	bool requestClose();

	// Seeds the type a dialog constructed with source == nullptr is for, so its
	// Source dropdown can still discover a matching source added to the scene
	// later (the empty state otherwise has no way to know what type it awaits).
	// No-op once a real source has been bound. UI thread only.
	void primeEmptySourceType(const QString &sourceId);

	// What a freshly-built property dialog needs before the registry shows it: ownership
	// (WA_DeleteOnClose), the window title, and — for a source-less open — the dropdown's search
	// type. Exclusion and the sidebar checked-state sync are the registry's job.
	static void prepareForShow(PLSSourcePropertyDialog *dlg, const QString &sourceId, obs_source_t *source);

	// Live dialogs in creation order; QPointer auto-nulls on destruction. UI thread only.
	static QVector<QPointer<PLSSourcePropertyDialog>> s_instances;
	// Per-type factories / sidebar buttons, populated by registerFactory().
	static QHash<QString, DialogFactory> s_factories;

	Ui::SourcePropertyDialog *ui = nullptr;
	QSplitter *m_previewSplitter = nullptr;
	// Owns the switching mechanism and the Source dropdown; drives this dialog through
	// ISPSourceBindHost. Everything that used to be bind()/follow()/onFrontendEvent() plus the
	// four reentrancy members lives in there now.
	SPSourceBinder *m_binder = nullptr;
	bool m_closePrompt = false;
	// Captured before frontend config advances to the next collection; never serialize its live scene into this file.
	QString m_collectionFile;
	// The binder has stopped following; the edited source stays alive until close confirmation.
	bool m_collectionUnloading = false;
	bool m_emptyState = false;
	// Unversioned source type id (captured at construction); feeds the empty
	// state's "No <type> source in this scene" text via its display name.
	std::string m_sourceTypeId;
	// Optional per-plugin empty-state override; empty => library default.
	QString m_emptyStateText;
	// The initial load runs in showEvent (not the ctor) so the subclass is fully
	// constructed before the binder dispatches onEditSourceChanged().
	bool m_dropdownPopulated = false;
	// Set once close is accepted. Stops preview recreation and adoption before deferred deletion.
	bool m_unloaded = false;
	obs_source_t *m_source = nullptr;
	// Preview fit-scale cap from setPreviewScaleLimit(); 0 = unlimited.
	float m_previewScaleLimit = 0.0f;
	// Snapshot of the source's settings taken by refreshOldSettings(): the revert target for
	// Cancel / Discard, and the side checkSettings() compares the current settings against.
	obs_data_t *m_oldSettings = nullptr;
	bool m_previewShowing = false;
};
