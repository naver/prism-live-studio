/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — SPSourceDropdown
 *
 * Controller behind the dialog's "Source" row. The row itself
 * (label + SPComboBox + spacer) is declared in ui/sourcepropertydialog.ui; this class
 * drives the combo.
 *
 * The list is deliberately NOT held as state. Collapsed, the combo carries exactly one
 * item: the name of the source being edited. The current scene's same-type sources are
 * enumerated only when the popup is about to open. The collapsed field shows the edited source, and the
 * expanded list reflects the current scene. This avoids keeping a cached list fresh against scene
 * composition, reorder and rename traffic.
 *
 * Pure controller: emits sourcePicked() for user picks. The owning dialog decides how to
 * react (unsaved-changes prompt, rebind, empty state) — see PLSSourcePropertyDialog.
 */

#pragma once

#include "source-property-export.h"

#include <obs.hpp>

#include <QByteArray>
#include <QObject>
#include <QVector>

class SPComboBox;

class LIBSOURCE_PROPERTY_API SPSourceDropdown : public QObject {
	Q_OBJECT
public:
	// `combo` is the dialog's ui->spSourceCombo; the dialog owns it.
	explicit SPSourceDropdown(SPComboBox *combo, QObject *parent = nullptr);

	// The unversioned source type id whose instances the popup lists. Set before the
	// first setDisplay(); not thread-safe to change afterwards.
	void setSourceTypeId(const char *unversionedTypeId);

	// Several accepted type ids instead of one, for a consumer whose row offers a fixed set
	// of source types rather than further instances of the one it edits (the Lens filter's
	// capture sources). Same constraints as setSourceTypeId(); the last call wins.
	void setSourceTypeIds(const QVector<QByteArray> &unversionedTypeIds);

	// The accepted ids, for an owner that has to resolve a target against the same set.
	const QVector<QByteArray> &sourceTypeIds() const { return m_typeIds; }

	// Collapsed state: show `cur`'s name and remember it as the edited source so the next
	// popup can highlight it. `cur` may be null (empty state), and may be a source that
	// does not belong to the current scene. Idempotent.
	void setDisplay(obs_source_t *cur);

signals:
	// The user picked another source in the popup. Never emitted for programmatic index
	// changes: the wiring uses activated(), not currentIndexChanged().
	void sourcePicked(OBSSource source);

private:
	static void onRenamed(void *data, calldata_t *cd);
	// Fill the combo from the current scene, in the main Sources list's visual order.
	// Runs on every popup open.
	void populate();

	SPComboBox *m_combo = nullptr;
	QVector<QByteArray> m_typeIds; // accepted unversioned ids; a single-type consumer holds one
	OBSWeakSource m_current;       // the edited source, as shown while collapsed
	// Index-aligned with the combo items. Only meaningful between a populate() and the
	// setDisplay() that follows it; never a list that has to stay fresh.
	QVector<OBSWeakSource> m_popupSources;
	OBSSignal m_renameSignal;
};
