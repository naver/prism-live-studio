/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "source-property-dialog.hpp"

#include "source-property-api.h"

#include "ui_sourcepropertydialog.h"

#include "OBSQTDisplay.hpp"
#include "display-helpers.hpp"
#include "pls-no-prism-source.hpp"
#include "sp-source-dropdown.hpp"
#include "sp-source-model.hpp"
#include "sp-locale.hpp"

#include "sp-css.hpp"
#include <libprism.h>
#include <liblog.h>
#include <libutils-api.h>    // pls_async_call_mt (signal thread -> UI thread)
#include <ISideBar.h>        // pls::ISideBar (sidebar checked-sync)
#include <IOBSBasicAPI.h>
#include <InstanceManager.h> // pls_query_instance

#include <obs.h>
#include <obs-frontend-api.h> // obs_frontend_get_current_scene
#include <obs-module.h>
#include <util/platform.h>

#include <algorithm>
#include <cstring>
#include <utility>

#include <QDialogButtonBox>
#include <QFileInfo>
#include <QHideEvent>
#include <QScopedValueRollback>
#include <QShowEvent>
#include <QSplitter>
#include "pls-property-dialog.h"

namespace {
QString currentSceneCollectionPath()
{
	const auto api = pls_query_instance<pls::IOBSBasicAPI>(pls::IID::OBSBasicAPI);
	return api ? api->getCurrentSceneCollectionPath() : QString();
}

bool writeSourceSettings(const QString &file, const char *uuid, const char *sourceId, obs_data_t *settings)
{
	if (!settings || file.isEmpty())
		return true;
	// Never resurrect a deleted collection or source, including from its .bak file.
	if (!QFileInfo::exists(file))
		return true;
	const QByteArray path = file.toUtf8();
	OBSDataAutoRelease root = obs_data_create_from_json_file(path.constData());
	if (!root) {
		PLS_INFO("libsource-property", "Could not read or parse scene collection %s", path.constData());
		return false;
	}
	OBSDataArrayAutoRelease sources = obs_data_get_array(root, "sources");
	for (size_t i = 0; i < obs_data_array_count(sources); ++i) {
		OBSDataAutoRelease item = obs_data_array_item(sources, i);
		if (std::strcmp(obs_data_get_string(item, "uuid"), uuid) != 0 || std::strcmp(obs_data_get_string(item, "id"), sourceId) != 0)
			continue;
		obs_data_set_obj(item, "settings", settings);
		const bool saved = obs_data_save_json_pretty_safe(root, path.constData(), "tmp", "bak");
		if (!saved)
			PLS_INFO("libsource-property", "Could not write source settings to %s", path.constData());
		return saved;
	}
	PLS_INFO("libsource-property", "Source settings skipped: source %s (%s) not found in scene collection %s", uuid, sourceId, path.constData());
	return true;
}

// The source label is outside the migrated dialog strings and still uses the
// OBS frontend locale, which keeps the existing source-list wording aligned.
QString frontendText(const char *key, const char *fallback)
{
	const char *text = obs_frontend_get_locale_string(key);
	return (text && *text) ? QString::fromUtf8(text) : QString::fromUtf8(fallback);
}

// The stylesheet base every source-property dialog shares. Kept in one place so
// loadCommonCss() rebuilds the exact same base the ctor applies.
QStringList spBaseCssNames()
{
	return {QStringLiteral("sliderspin"), QStringLiteral("spinbox"),
		QStringLiteral("source-property-common")};
}
} // namespace

QVector<QPointer<PLSSourcePropertyDialog>> PLSSourcePropertyDialog::s_instances;
QHash<QString, PLSSourcePropertyDialog::DialogFactory> PLSSourcePropertyDialog::s_factories;

void PLSSourcePropertyDialog::loadCommonCss(const pls::CssList &derivedCss)
{
	sp_init_css();
	pls::CssList cssList{pls::Css{QStringLiteral("libsource-property"), spBaseCssNames()}};
	cssList.append(derivedCss);
	pls_set_widget_css(this, cssList, {QStringLiteral("Components")});
}

PLSSourcePropertyDialog::PLSSourcePropertyDialog(obs_source_t *source, QWidget *parent) : QDialog(parent), ui(new Ui::SourcePropertyDialog)
{
	// CloseDialogs() relies on DeferredDelete to release source refs before its leak check.
	setAttribute(Qt::WA_DeleteOnClose);
	// Register (weak QPointer) so the close-all flow can reach this dialog.
	s_instances.append(this);
	// And with the shared registry, which is what makes the one-panel-at-a-time rule span
	// windows that are not property dialogs.
	SPWindowRegistry::instance().attach(this);

	static bool initedCore = false;
	if (!initedCore) {
		initedCore = true;
		pls_handler_close_prism_property_request(&notify_close_prism_property_dialog);
	}

	m_source = obs_source_get_ref(source);
	m_collectionFile = currentSceneCollectionPath();
	if (m_source)
		m_sourceTypeId = obs_source_get_unversioned_id(m_source);

	// Snapshot settings at open time for Cancel/Discard revert + change detection.
	refreshOldSettings();

	ui->setupUi(this);
	ui->previewStack->setAttribute(Qt::WA_NativeWindow);

	// Source label + dialog buttons use libsource-property's own locale keys
	// (ported from the previous PRISM version) instead of OBS core keys, so the
	// dialog's wording is decoupled from OBS core. Subclasses may
	// still override the button texts later via setButtonTexts().
	ui->spSourceLabel->setText(sp_tr("SourceProperty.Source"));
	setButtonTexts(sp_tr("SourceProperty.Defaults"), sp_tr("SourceProperty.Cancel"), sp_tr("SourceProperty.OK"));

	ui->spEmptyPage->addPrismSourceButton()->setText(sp_tr("SourceProperty.AddPrismSource"));
	connect(ui->spEmptyPage->addPrismSourceButton(), &QPushButton::clicked, this, &PLSSourcePropertyDialog::onAddSourceClicked);

	connect(ui->okButton, &QPushButton::clicked, this, &PLSSourcePropertyDialog::onOkClicked);
	connect(ui->cancelButton, &QPushButton::clicked, this, &PLSSourcePropertyDialog::onCancelClicked);
	connect(ui->defaultsButton, &QPushButton::clicked, this, &PLSSourcePropertyDialog::onDefaultsClicked);

	// Render the source into the preview once its display exists.
	if (m_source) {
		obs_source_inc_showing(m_source);
		m_previewShowing = true;
	}
	connect(ui->preview, &OBSQTDisplay::DisplayCreated, this, [this]() {
		if (!m_unloaded && m_source)
			obs_display_add_draw_callback(ui->preview->GetDisplay(), PLSSourcePropertyDialog::DrawPreview, this);
	});

	// pls_alert_view() owns the styling of its dynamically created PLSAlertView child.
	loadCommonCss();

	ui->bottomDivider->setAttribute(Qt::WA_StyledBackground, true);

	setPreviewResizable(true);

	// "Source" row: the binder owns the dropdown and all switching; this dialog only supplies
	// policy through ISPSourceBindHost. The first binding is deferred to showEvent().
	m_binder = new SPSourceBinder(ui->spSourceCombo, this, this);
	if (m_source)
		m_binder->setSourceTypeId(obs_source_get_unversioned_id(m_source));
}

PLSSourcePropertyDialog::~PLSSourcePropertyDialog()
{
	// The registry holds a raw pointer (ISPExclusiveWindow is not a QObject), so this has to be
	// symmetric with the attach in the constructor.
	SPWindowRegistry::instance().detach(this);

	// The binder owns the frontend subscription and drops it in its own destructor.
	if (ui->preview && ui->preview->GetDisplay())
		obs_display_remove_draw_callback(ui->preview->GetDisplay(), PLSSourcePropertyDialog::DrawPreview, this);
	if (m_source && m_previewShowing)
		obs_source_dec_showing(m_source);
	obs_data_release(m_oldSettings);
	obs_source_release(m_source);
	delete ui;
}

void PLSSourcePropertyDialog::persistSourceSettings()
{
	if (!m_source || (!m_collectionUnloading && !pls_is_app_exiting()))
		return;
	// OBS saved before teardown; rollback must also restore the source's original collection file.
	OBSDataAutoRelease settings = obs_source_get_settings(m_source);
	writeSourceSettings(m_collectionFile, obs_source_get_uuid(m_source), obs_source_get_unversioned_id(m_source), settings);
}

void PLSSourcePropertyDialog::setContentWidget(QWidget *w)
{
	if (w)
		ui->contentContainerLayout->addWidget(w);
}

void PLSSourcePropertyDialog::setTitle(const QString &title)
{
	setWindowTitle(title);
}

OBSQTDisplay *PLSSourcePropertyDialog::previewDisplay() const
{
	return ui->preview;
}

void PLSSourcePropertyDialog::setPreviewResizable(bool on)
{
	if (!on || m_previewSplitter)
		return;
	// Re-home the [previewStack][content] rows into a splitter; lift the
	// stack's max-height cap so the handle can move it. previewStack (not
	// preview itself) is the direct rootLayout/splitter child now that the
	// preview area is a page stack (see insertPreviewPage/switchPreviewPage).
	m_previewSplitter = new QSplitter(Qt::Vertical, this);
	m_previewSplitter->setObjectName(QStringLiteral("previewSplitter"));
	m_previewSplitter->setChildrenCollapsible(false);
	// The preview's slot is not always index 0 (an enabled Source row sits above).
	const int slot = ui->rootLayout->indexOf(ui->previewStack);
	ui->rootLayout->removeWidget(ui->previewStack);
	ui->rootLayout->removeWidget(ui->contentContainer);
	m_previewSplitter->addWidget(ui->previewStack);
	m_previewSplitter->addWidget(ui->contentContainer);
	m_previewSplitter->setStretchFactor(0, 0);
	m_previewSplitter->setStretchFactor(1, 1);
	ui->previewStack->setMaximumHeight(QWIDGETSIZE_MAX);
	ui->previewStack->setMinimumHeight(100);
	ui->rootLayout->insertWidget(slot, m_previewSplitter, 1);
	m_previewSplitter->setSizes({250, 404}); // explicit initial split
}

void PLSSourcePropertyDialog::setPreviewFixedHeight(int height)
{
	// previewStack (not preview) is the direct rootLayout/splitter child after
	// setPreviewResizable()'s migration; fixing preview's own height no longer
	// constrains the stack itself.
	ui->previewStack->setFixedHeight(height);
}

void PLSSourcePropertyDialog::setPreviewScaleLimit(float limit)
{
	// 0 (or negative) restores unlimited fit scaling.
	m_previewScaleLimit = limit > 0.0f ? limit : 0.0f;
}

void PLSSourcePropertyDialog::insertPreviewPage(QWidget *w)
{
	if (!w)
		return;
	ui->previewStack->addWidget(w);
	// Forces w's stylesheet (e.g. QrCodeView's QSS "min-height: 330px") to
	// apply now: Qt only bakes QSS box-model properties into minimumHeight()
	// via style polish, which setStyleSheet() alone does not run synchronously
	// -- it's otherwise deferred to first show(), and insertPreviewPage() is
	// called from a subclass constructor, before the dialog is ever shown.
	// Without this, minimumSizeHint()/minimumHeight() below would still read
	// their unpolished (pre-QSS) values.
	w->ensurePolished();
	// Raises previewStack's own floor to the page's real minimum (matches Qt's
	// qSmartMinSize precedence: explicit minimumSize wins over minimumSizeHint),
	// so the splitter handle can no longer drag it below that -- otherwise the
	// fixed 100px floor set in setPreviewResizable() (before any page exists)
	// would let a page like QrCodeView get squeezed.
	const int need = qMax(w->minimumSizeHint().height(), w->minimumHeight());
	if (need > ui->previewStack->minimumHeight())
		ui->previewStack->setMinimumHeight(need);
}

void PLSSourcePropertyDialog::switchPreviewPage(int index)
{
	if (index < 0 || index >= ui->previewStack->count())
		return;
	if (index == ui->previewStack->currentIndex())
		return;
	ui->previewStack->setCurrentIndex(index);
}

void PLSSourcePropertyDialog::setAcceptEnabled(bool enabled)
{
	ui->okButton->setEnabled(enabled);
}

void PLSSourcePropertyDialog::setButtonTexts(const QString &defaultsText, const QString &cancelText, const QString &okText)
{
	ui->defaultsButton->setText(defaultsText);
	ui->cancelButton->setText(cancelText);
	ui->okButton->setText(okText);
}

void PLSSourcePropertyDialog::setEmptyStateText(const QString &text)
{
	// Optional per-plugin override; when unset, updateEmptyState() falls back to
	// the library-owned localized default (sp_tr + source display name).
	m_emptyStateText = text;
	if (m_emptyState)
		ui->spEmptyPage->emptyStateLabel()->setText(text);
}

bool PLSSourcePropertyDialog::confirmSwitch(bool cancelable)
{
	QPointer<PLSSourcePropertyDialog> self(this);
	const bool proceed = confirmChanges(cancelable);
	if (self && !m_unloaded && m_collectionUnloading && !m_source)
		finishClose(Rejected); // the stack-owned confirmation has returned
	return proceed;
}

bool PLSSourcePropertyDialog::confirmChanges(bool cancelable, int *closeResult)
{
	if (closeResult)
		*closeResult = Rejected;
	// Nothing worth asking about: let the binder proceed.
	if (!m_source || obs_source_removed(m_source) || !hasUnsavedChanges())
		return true;

	// Keep only data across the modal: collection unload must still release the source.
	const QString collectionFile = m_collectionFile;
	const QByteArray uuid = obs_source_get_uuid(m_source);
	const QByteArray sourceId = obs_source_get_unversioned_id(m_source);
	const OBSData oldSettings = m_oldSettings;
	QPointer<PLSSourcePropertyDialog> self(this);
	const int answer = cancelable ? promptUnsavedChanges() : promptKeepOrDiscard();
	if (answer == QDialogButtonBox::Discard) {
		// OBS may have saved live edits before unloading; Discard must restore the original file.
		if (!self || m_unloaded || !m_source)
			writeSourceSettings(collectionFile, uuid.constData(), sourceId.constData(), oldSettings);
		else {
			onSourceSwitchDiscard();
			if (self)
				persistSourceSettings();
		}
		return true;
	}

	// A modal can close or destroy this dialog through a nested event.
	if (!self || m_unloaded || !m_source)
		return true;

	if (answer == QDialogButtonBox::Save) {
		// Settings are already live-applied, but a subclass may hold UI state it only writes on
		// accept (e.g. the active tab). Flush it while the outgoing source is still bound, so
		// Save means the same thing as OK.
		if (canAccept()) {
			// canAccept() runs a modal of its own in some subclasses, so the same question
			// applies again before the flush.
			if (!self || m_unloaded || !m_source)
				return true;
			onAccept();
			if (!self || m_unloaded || !m_source)
				return true;
			if (closeResult)
				*closeResult = Accepted;
			return true;
		}
		if (!self || m_unloaded || !m_source) {
			// Validation vetoed Save; a finished dialog can no longer stay open for correction.
			writeSourceSettings(collectionFile, uuid.constData(), sourceId.constData(), oldSettings);
			return true;
		}
		if (cancelable)
			return false; // vetoed: keep editing this source, change nothing
		// A passive follow cannot stop here: OBS has already switched, and staying put would
		// leave the panel on a source the current scene does not contain. Discard the rejected
		// edits before following the new source.
		onSourceSwitchDiscard();
		if (self)
			persistSourceSettings();
		return true;
	}

	if (cancelable)
		return false; // the user takes their own switch back; nothing moves

	// A two-button prompt answered any other way (Esc / X, whose mapping is not verified) keeps
	// the live edits and follows. Failing towards "keep" never loses data, and following is not
	// optional here: OBS has already changed the scene.
	return true;
}

void PLSSourcePropertyDialog::adoptBoundSource(obs_source_t *source)
{
	if (m_unloaded)
		return;
	// Preview rendering and showing-refs follow the edited source. Skipped when the binder is
	// re-running the hooks for the same source (the initial load): releasing then re-reffing the
	// identical pointer risks freeing it if this dialog held the last ref.
	if (m_source != source) {
		obs_display_t *display = ui->preview->GetDisplay();
		// Wait for any in-flight DrawPreview before releasing its source.
		obs_display_remove_draw_callback(display, PLSSourcePropertyDialog::DrawPreview, this);
		if (m_source && m_previewShowing)
			obs_source_dec_showing(m_source);
		obs_source_release(m_source);
		m_source = obs_source_get_ref(source);
		m_collectionFile = currentSceneCollectionPath();
		m_previewShowing = false;
		if (m_source) {
			obs_source_inc_showing(m_source);
			m_previewShowing = true;
		}
		if (!m_unloaded && m_source)
			obs_display_add_draw_callback(display, PLSSourcePropertyDialog::DrawPreview, this);
	}

	refreshOldSettings();
	onEditSourceChanged(m_source);
	updateEmptyState(!m_source);
}

void PLSSourcePropertyDialog::releaseForCollectionUnload()
{
	m_collectionUnloading = true;
	// An existing modal blocks close-time deletion. Unbind without deleting its stack alert;
	// confirmChanges() will ignore the stale answer once the nested event loop returns.
	if (m_closePrompt || (m_binder && m_binder->isPrompting()))
		adoptBoundSource(nullptr);
}

void PLSSourcePropertyDialog::finishClose(int result)
{
	m_unloaded = true;
	// Stop rendering before the close hides native preview widgets. Source refs are released
	// by the destructor when ClearSceneData() drains DeferredDelete, just like built-in sources.
	obs_display_remove_draw_callback(ui->preview->GetDisplay(), PLSSourcePropertyDialog::DrawPreview, this);
	done(result);
}

void PLSSourcePropertyDialog::onSourceSwitchDiscard()
{
	obs_source_reset_settings(m_source, m_oldSettings);
	obs_source_update(m_source, nullptr);
}

void PLSSourcePropertyDialog::updateEmptyState(bool empty)
{
	if (empty == m_emptyState)
		return;
	m_emptyState = empty;

	const bool show = !empty;
	ui->spSourceRow->setVisible(show);
	if (m_previewSplitter)
		m_previewSplitter->setVisible(show);
	else
		ui->preview->setVisible(show);
	ui->contentContainer->setVisible(show);
	ui->bottomDivider->setVisible(show);
	ui->defaultsButton->setVisible(show);
	ui->cancelButton->setVisible(show);
	ui->okButton->setVisible(show);

	// Library-owned localized empty state: "No <type> source in this
	// scene", where <type> is the source's display name (localized by its own
	// module). A per-plugin setEmptyStateText() override wins when set.
	if (empty) {
		const char *displayName = m_sourceTypeId.empty() ? nullptr : obs_source_get_display_name(m_sourceTypeId.c_str());
		ui->spEmptyPage->emptyStateLabel()->setText(m_emptyStateText.isEmpty() ? sp_tr("SourceProperty.EmptyState").arg(QString::fromUtf8(displayName ? displayName : "")) : m_emptyStateText);
	}
	ui->spEmptyPage->setVisible(empty);
}

void PLSSourcePropertyDialog::refreshOldSettings()
{
	obs_data_release(m_oldSettings);
	m_oldSettings = obs_data_create();
	if (m_source) {
		obs_data_t *s = obs_source_get_settings(m_source);
		obs_data_apply(m_oldSettings, s);
		obs_data_release(s);
	}
}

int PLSSourcePropertyDialog::checkSettings() const
{
	if (!m_source)
		return 0;
	obs_data_t *cur = obs_source_get_settings(m_source);
	// Same comparison 5.1.3 made (OBSBasicProperties::CheckSettings): user values only, on
	// both sides. obs_data_get_json_with_defaults() cannot be used against the snapshot --
	// obs_data_apply() copies only user values (copy_item skips an item with no data_size),
	// so the standalone copy has no defaults to serialize and every setting left at its
	// default would read as a change. The two pointers come from different obs_data objects,
	// each with its own internal json buffer, so neither call invalidates the other.
	const char *a = obs_data_get_json(cur);
	const char *b = obs_data_get_json(m_oldSettings);
	const int diff = (a && b) ? std::strcmp(a, b) : 1;
	obs_data_release(cur);
	return diff;
}

void PLSSourcePropertyDialog::onOkClicked()
{
	const QString collectionFile = m_collectionFile;
	const QByteArray uuid = obs_source_get_uuid(m_source);
	const QByteArray sourceId = obs_source_get_unversioned_id(m_source);
	const OBSData oldSettings = m_oldSettings;
	QPointer<PLSSourcePropertyDialog> self(this);
	SPSourceBinder::ScopedHostBlock block(m_binder);
	const bool accepted = canAccept(); // subclasses may run a modal
	if (!accepted) {
		if (!self || m_unloaded || !m_source)
			writeSourceSettings(collectionFile, uuid.constData(), sourceId.constData(), oldSettings);
		return;
	}
	if (!self || m_unloaded || !m_source)
		return;
	onAccept(); // subclass may flush pending edits
	if (!self || m_unloaded || !m_source)
		return;
	done(Accepted); // settings are already live-applied
}

void PLSSourcePropertyDialog::onCancelClicked()
{
	// Revert this session's edits to the open-time snapshot, then close silently.
	if (m_source) {
		obs_source_reset_settings(m_source, m_oldSettings);
		obs_source_update(m_source, nullptr);
		persistSourceSettings();
	}
	done(Rejected);
}

QString getSourceName(const char *id)
{
	if (!id)
		return "";

	const char *v_id = obs_get_latest_input_type_id(id);
	const char *name = obs_source_get_display_name(v_id);
	if (!name)
		return "";

	QString placeHolderText = QString::fromUtf8(name);
	QString text{placeHolderText};
	int i = 2;
	OBSSourceAutoRelease source = nullptr;
	while ((source = obs_get_source_by_name(text.toStdString().c_str()))) {
		text = QString("%1 %2").arg(placeHolderText).arg(i++);
	}

	return text;
}

void PLSSourcePropertyDialog::onAddSourceClicked()
{
	OBSSourceAutoRelease sceneSource = sp_source_model::currentSceneSource();
	if (!sceneSource)
		return;

	obs_scene_t *scene = obs_scene_from_source(sceneSource);
	if (!scene)
		return;

	auto name = getSourceName(m_sourceTypeId.c_str());
	if (name.isEmpty())
		return;

	const char *v_id = obs_get_latest_input_type_id(m_sourceTypeId.c_str());
	OBSSourceAutoRelease source = obs_source_create(v_id, name.toStdString().c_str(), NULL, nullptr);
	if (source)
		obs_scene_add(scene, source);
}

int PLSSourcePropertyDialog::promptUnsavedChanges()
{
	return pls_alert_view(this, sp_tr("Basic.PropertiesWindow.ConfirmTitle"), sp_tr("Basic.PropertiesWindow.Confirm"),
			      {{QDialogButtonBox::Save, sp_tr("Basic.PropertiesWindow.Save")},
			       {QDialogButtonBox::Discard, sp_tr("Basic.PropertiesWindow.Discard")},
			       {QDialogButtonBox::Cancel, sp_tr("Basic.PropertiesWindow.Cancel")}},
			      QDialogButtonBox::Save);
}

int PLSSourcePropertyDialog::promptKeepOrDiscard()
{
	// No Cancel, and no way out of the alert either: the switch has already happened, so the
	// user has to say what becomes of the edits. dismissable=false hides the title-bar X and
	// makes Esc / Alt+F4 no-ops.
	return pls_alert_view(this, sp_tr("Basic.PropertiesWindow.ConfirmTitle"), sp_tr("Basic.PropertiesWindow.Confirm"),
			      {{QDialogButtonBox::Save, sp_tr("Basic.PropertiesWindow.Save")}, {QDialogButtonBox::Discard, sp_tr("Basic.PropertiesWindow.Discard")}}, QDialogButtonBox::Save,
			      /*dismissable=*/false);
}

void PLSSourcePropertyDialog::reject()
{
	if (m_closePrompt || m_unloaded || (m_binder && m_binder->isPrompting())) {
		// A second unload may arrive after the binder stopped receiving frontend events.
		if (!m_unloaded && m_collectionUnloading)
			adoptBoundSource(nullptr);
		return;
	}
	QPointer<PLSSourcePropertyDialog> self(this);
	m_closePrompt = true;
	int result = Rejected;
	bool proceed;
	{
		SPSourceBinder::ScopedHostBlock block(m_binder);
		// OBS is already unloading the collection and cannot honor Cancel here.
		proceed = confirmChanges(!m_collectionUnloading && !pls_is_app_exiting(), &result);
	}
	if (!self)
		return;
	m_closePrompt = false;
	if (proceed && !m_unloaded)
		finishClose(result);
}

void PLSSourcePropertyDialog::onDefaultsClicked()
{
	if (m_unloaded)
		return;

	QPointer<PLSSourcePropertyDialog> self(this);
	// Keep the stack-owned confirmation alive until its nested event loop returns.
	SPSourceBinder::ScopedHostBlock block(m_binder);
	const auto answer = pls_alert_view(this, sp_tr("Basic.PropertiesWindow.ResetTitle"), sp_tr("Basic.PropertiesWindow.Reset"),
					   {{QDialogButtonBox::Yes, sp_tr("Basic.PropertiesWindow.Yes")}, {QDialogButtonBox::No, sp_tr("Basic.PropertiesWindow.No")}}, QDialogButtonBox::Yes);
	if (!self || m_unloaded || answer != QDialogButtonBox::Yes)
		return;

	if (!m_collectionUnloading && m_source && !obs_source_removed(m_source)) {
		obs_data_t *settings = obs_source_get_settings(m_source);
		obs_data_clear(settings);
		obs_source_update(m_source, settings);
		obs_data_release(settings);

		if (self && !m_unloaded && !m_collectionUnloading && m_source)
			onRestoreDefaults(); // subclass repopulates from the defaults
	}
}

void PLSSourcePropertyDialog::DrawPreview(void *data, uint32_t cx, uint32_t cy)
{
	auto *self = static_cast<PLSSourcePropertyDialog *>(data);
	if (!self->m_source || obs_source_removed(self->m_source))
		return;

	const uint32_t sourceCX = std::max(obs_source_get_width(self->m_source), 1u);
	const uint32_t sourceCY = std::max(obs_source_get_height(self->m_source), 1u);
	int x = 0, y = 0;
	float scale = 1.0f;
	GetScaleAndCenterPosWithLimit(int(sourceCX), int(sourceCY), int(cx), int(cy), x, y, scale,
				      self->m_previewScaleLimit);
	const QSize pixelSize = GetScaledSourcePixelSize(int(sourceCX), int(sourceCY), scale);
	const int newCX = pixelSize.width();
	const int newCY = pixelSize.height();

	gs_viewport_push();
	gs_projection_push();
	const bool previous = gs_set_linear_srgb(true);
	gs_ortho(0.0f, float(sourceCX), 0.0f, float(sourceCY), -100.0f, 100.0f);
	gs_set_viewport(x, y, newCX, newCY);
	obs_source_video_render(self->m_source);
	gs_set_linear_srgb(previous);
	gs_projection_pop();
	gs_viewport_pop();
}

void PLSSourcePropertyDialog::showEvent(QShowEvent *e)
{
	QDialog::showEvent(e);
	// Initial load, deferred from the ctor so the subclass is fully constructed first:
	// virtual dispatch to onEditSourceChanged() only reaches a subclass override once its
	// own constructor has run, which showEvent() guarantees.
	if (!m_dropdownPopulated) {
		m_dropdownPopulated = true;
		// m_source may already be set by the ctor, in which case the binder re-runs the adopt
		// hook for it once (the baseline capture and onEditSourceChanged() still have to
		// happen); a null m_source means "opened from a sidebar button", and the binder applies
		// the default-selection rule or lands in the empty state.
		m_binder->start(m_source);
	}
	// Notify owners only for programmatic shows, not window-manager restores.
	if (!e->spontaneous()) {
		emit visibilityChanged(true);
		SPWindowRegistry::instance().notifyVisibilityChanged(this, true);
	}
}

void PLSSourcePropertyDialog::hideEvent(QHideEvent *e)
{
	QDialog::hideEvent(e);
	// Every close path ends in hide(): the single place that reports "closed".
	// Ignore spontaneous hides (minimize) so the owner's checked state survives.
	if (!e->spontaneous()) {
		emit visibilityChanged(false);
		SPWindowRegistry::instance().notifyVisibilityChanged(this, false);
	}
}

bool PLSSourcePropertyDialog::matchesKey(const QString &key) const
{
	// Two identities, both needed: the source actually bound, and the type this dialog was
	// primed with while nothing is bound yet. Matching only the former would miss a
	// freshly-opened sidebar page that has not resolved a source.
	if (m_source) {
		if (const char *id = obs_source_get_id(m_source); id && key == QString::fromUtf8(id))
			return true;
	}
	return !m_sourceTypeId.empty() && key == QString::fromUtf8(m_sourceTypeId.c_str());
}

void PLSSourcePropertyDialog::showWindow()
{
	show();
	raise();
	activateWindow();
}

bool PLSSourcePropertyDialog::requestClose()
{
	if (!isVisible())
		return true; // already hidden

	// close() -> QDialog::closeEvent() -> reject() (the X / Esc prompt path). If
	// the user cancels, the dialog stays visible; if it delete-on-closes, the
	// object may be gone (guard handles that).
	QPointer<PLSSourcePropertyDialog> guard(this);
	close();
	return !guard || !guard->isVisible();
}

void PLSSourcePropertyDialog::notifyCloseAll(bool &all_closed)
{
	closeAllExcept(nullptr, all_closed);
}

void PLSSourcePropertyDialog::closeAllExcept(PLSSourcePropertyDialog *except, bool &all_closed)
{
	// Now spans every registered window, not just property dialogs, so this also closes PRISM
	// Lens's panel -- which is the point of the shared registry.
	all_closed = SPWindowRegistry::instance().closeAllExcept(except);
}

bool PLSSourcePropertyDialog::showExclusively(PLSSourcePropertyDialog *target)
{
	// Kept for callers re-showing a dialog they already hold (timer, viewer-count). Exclusion now
	// spans every registered window, not just property dialogs.
	return SPWindowRegistry::instance().showExclusively(target);
}

void PLSSourcePropertyDialog::registerFactory(const QString &sourceId, DialogFactory factory, std::optional<pls::SideBarButtonIndex> sidebarButton)
{
	if (sourceId.isEmpty() || !factory)
		return;
	s_factories.insert(sourceId, std::move(factory));

	// The registry owns exclusion, the sidebar checked-state sync and the toggle protocol; this
	// lambda contributes only what is specific to a property dialog. Looked up through
	// s_factories rather than captured so a re-registration of the same id takes effect.
	SPWindowRegistry::instance().registerWindow(
		sourceId,
		[sourceId](obs_source_t *source) -> ISPExclusiveWindow * {
			auto it = s_factories.constFind(sourceId);
			if (it == s_factories.constEnd() || !it.value())
				return nullptr;
			PLSSourcePropertyDialog *dlg = it.value()(source);
			if (!dlg)
				return nullptr;
			prepareForShow(dlg, sourceId, source);
			return dlg;
		},
		sidebarButton);
}

void PLSSourcePropertyDialog::prepareForShow(PLSSourcePropertyDialog *dlg, const QString &sourceId, obs_source_t *source)
{
	dlg->setAttribute(Qt::WA_DeleteOnClose);

	assert(!sourceId.isEmpty());
	if (const char *display_name = obs_source_get_display_name(sourceId.toStdString().c_str()); display_name)
		dlg->setTitle(QString::fromUtf8(display_name));

	// Opened source-less (from the sidebar): seed the dropdown's search type so its own
	// refresh() can apply the default-selection rule for the right type. A dialog opened for a
	// specific source has nothing to prime.
	if (!source)
		dlg->primeEmptySourceType(sourceId);
}

PLSSourcePropertyDialog *PLSSourcePropertyDialog::createForSource(obs_source_t *source)
{
	if (!source)
		return nullptr;
	const char *id = obs_source_get_id(source);
	if (!id)
		return nullptr;
	auto it = s_factories.constFind(QString::fromUtf8(id));
	if (it == s_factories.constEnd() || !it.value())
		return nullptr;
	return it.value()(source);
}

PLSSourcePropertyDialog *PLSSourcePropertyDialog::findForSource(obs_source_t *source)
{
	if (!source)
		return nullptr;
	for (const QPointer<PLSSourcePropertyDialog> &dlg : s_instances)
		if (dlg && dlg->m_source == source)
			return dlg;
	return nullptr;
}

bool PLSSourcePropertyDialog::hasVisibleForSourceId(const char *sourceId)
{
	if (!sourceId)
		return false;
	return SPWindowRegistry::instance().hasVisibleForKey(QString::fromUtf8(sourceId));
}

bool PLSSourcePropertyDialog::closeForSourceId(const char *sourceId)
{
	if (!sourceId)
		return true;
	return SPWindowRegistry::instance().closeForKey(QString::fromUtf8(sourceId));
}

PLSSourcePropertyDialog *PLSSourcePropertyDialog::openForSource(obs_source_t *source)
{
	if (!source)
		return nullptr;
	const char *id = obs_source_get_id(source);
	if (!id)
		return nullptr;

	// dynamic_cast, not static_cast: the registry hands back the ISPExclusiveWindow subobject,
	// and a key could in principle be claimed by a window that is not a property dialog.
	return dynamic_cast<PLSSourcePropertyDialog *>(SPWindowRegistry::instance().openForKey(QString::fromUtf8(id), source));
}

void PLSSourcePropertyDialog::primeEmptySourceType(const QString &sourceId)
{
	if (m_source || sourceId.isEmpty())
		return; // only meaningful for a dialog opened with no backing source
	m_sourceTypeId = sourceId.toUtf8().constData();
	m_binder->setSourceTypeId(sourceId.toUtf8().constData());
}

void PLSSourcePropertyDialog::openSidebarProperty(const char *sourceId, bool checked)
{
	if (!sourceId)
		return;
	// The whole toggle protocol -- revert-on-failure, keeping the button checked across a modal
	// close prompt, closing the OBS-owned window first -- lives in the registry now, shared with
	// windows that are not property dialogs.
	SPWindowRegistry::instance().toggleFromSidebar(QString::fromUtf8(sourceId), checked);
}

void notify_close_prism_property_dialog(bool *all_closed)
{
	PLSSourcePropertyDialog::notifyCloseAll(*all_closed);
}
