/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "sp-source-dropdown.hpp"

#include "sp-combobox.hpp"
#include "sp-source-model.hpp"

#include <libutils-api.h>

#include <QAbstractItemView>

SPSourceDropdown::SPSourceDropdown(SPComboBox *combo, QObject *parent) : QObject(parent), m_combo(combo)
{
	connect(m_combo, &SPComboBox::aboutToShowPopup, this, &SPSourceDropdown::populate);

	// activated() fires only on user interaction, so populate()/setDisplay() cannot make
	// it look like a pick. That is what removes the need for a suppression flag.
	//
	// index refers to the list populate() built, and Qt reports it as the combo's
	// currentIndex at emission time — not as the row captured when the item was clicked.
	// Both m_popupSources and the combo's items must therefore still be the popup's when
	// this runs; see the popupClosed wiring below for how that is guaranteed.
	connect(m_combo, &QComboBox::activated, this, [this](int index) {
		if (index < 0 || index >= m_popupSources.size())
			return;
		// The scene can drop a source while the popup is open.
		if (OBSSource picked = OBSGetStrongRef(m_popupSources[index]))
			emit sourcePicked(picked);
	});

	// Closing without a pick leaves the popup's items in the combo, and the edited source may
	// not even be among them, which would leave the closed combo blank. So the
	// collapsed text has to be restored — but NOT synchronously: Qt emits popupClosed before
	// activated, and since activated carries the current index rather than the clicked row,
	// clearing the combo here would make every pick report index 0. Queue it instead
	// (pls_async_call_mt is Qt::QueuedConnection even on this thread), so activated() sees
	// the untouched popup. On a pick, bind() -> setDisplay() has already set the final text
	// by the time this runs, and setDisplay() is idempotent.
	connect(m_combo, &SPComboBox::popupClosed, this, [this]() { pls_async_call_mt(this, [this]() { setDisplay(OBSGetStrongRef(m_current)); }); });

	// Renames can come from any thread.
	m_renameSignal.Connect(obs_get_signal_handler(), "source_rename", onRenamed, this);
}

void SPSourceDropdown::setSourceTypeId(const char *unversionedTypeId)
{
	m_typeIds.clear();
	if (unversionedTypeId && *unversionedTypeId)
		m_typeIds.push_back(QByteArray(unversionedTypeId));
}

void SPSourceDropdown::setSourceTypeIds(const QVector<QByteArray> &unversionedTypeIds)
{
	m_typeIds = unversionedTypeIds;
}

void SPSourceDropdown::setDisplay(obs_source_t *cur)
{
	m_current = cur ? OBSGetWeakRef(cur) : OBSWeakSource();
	// Only the visible text is this function's business. m_popupSources must NOT be touched
	// here: this runs from popupClosed, and Qt does not promise that activated() has already
	// been delivered by then — clearing the list the pick resolves through would either drop
	// the pick (index out of range) or resolve it to the wrong source.
	m_combo->clear();
	if (cur)
		m_combo->addItem(QString::fromUtf8(obs_source_get_name(cur)));
}

void SPSourceDropdown::populate()
{
	const QVector<sp_source_model::Entry> entries = sp_source_model::enumCurrentScene(m_typeIds);
	const OBSSource cur = OBSGetStrongRef(m_current);

	m_combo->clear();
	m_popupSources.clear();
	int currentIdx = -1;
	for (const sp_source_model::Entry &e : entries) {
		if (cur && obs_weak_source_references_source(e.source, cur))
			currentIdx = m_combo->count();
		m_combo->addItem(e.name);
		m_popupSources.push_back(e.source);
	}
	// -1 when the edited source does not belong to the current scene. The popup keeps the
	// outgoing Source out of the new scene's option list while the Sidebar still edits it.
	m_combo->setCurrentIndex(currentIdx);
}

void SPSourceDropdown::onRenamed(void *data, calldata_t *cd)
{
	auto *self = static_cast<SPSourceDropdown *>(data);
	auto *renamed = static_cast<obs_source_t *>(calldata_ptr(cd, "source"));
	// Take a weak ref here (the source is alive for the duration of the signal) and do
	// every comparison on the UI thread: m_current is written there, so reading it from a
	// signal thread would be a race.
	const OBSWeakSource weakRenamed = renamed ? OBSGetWeakRef(renamed) : OBSWeakSource();
	if (!weakRenamed)
		return;

	pls_async_call_mt(self, [self, weakRenamed]() {
		const OBSSource cur = OBSGetStrongRef(self->m_current);
		if (!obs_weak_source_references_source(weakRenamed, cur))
			return;
		// Rebuilding is only safe while the popup is down; with it up the list is on
		// screen and has to be refilled in place so the open list reflects renames.
		if (self->m_combo->view() && self->m_combo->view()->isVisible())
			self->populate();
		else
			self->setDisplay(cur);
	});
}
