/**
 * Copyright Off World Live Ltd (https://offworld.live), 2019-2021
 *
 * and licenced under the GPL v2 (https://www.gnu.org/licenses/old-licenses/gpl-2.0.en.html)
 *
 * Many thanks to authors of https://github.com/baffler/OBS-OpenVR-Input-Plugin which
 * was used as guidance to working with the OBS Studio APIs
 */

#include "win-spout-output-settings.h"
#include "ui_win-spout-output-settings.h"
#include <QHideEvent>
#include <obs-frontend-api.h>
#include <util/config-file.h>
#include "../win-spout-config.h"
#include "../win-spout.h"

win_spout_output_settings::win_spout_output_settings(QWidget *parent) : QDialog(parent), ui(new Ui::win_spout_output_settings)
{
	ui->setupUi(this);
	setFixedSize(QSize(410, 269));
	setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);
	connect(ui->pushButton_start, SIGNAL(clicked(bool)), this, SLOT(on_start()));
	connect(ui->pushButton_stop, SIGNAL(clicked(bool)), this, SLOT(on_stop()));

	win_spout_config *config = win_spout_config::get();

	setWindowTitle(obs_module_text("spoutoutputsettings"));
	ui->label_spoutname->setText(obs_module_text("spoutoutputname"));
	ui->checkBox_auto->setText(obs_module_text("spoutoutputautostart"));
	ui->pushButton_start->setText(obs_module_text("spoutoutputstart"));
	ui->pushButton_stop->setText(obs_module_text("spoutoutputstop"));
	ui->checkBox_auto->setChecked(config->auto_start);
	ui->lineEdit_spoutname->setText(config->spout_output_name);

	set_started_button_state(true);
}

void win_spout_output_settings::startAutomatically()
{
	if (m_autoStartHandled)
		return;
	m_autoStartHandled = true;
	if (ui->checkBox_auto->isChecked())
		on_start();
}

void win_spout_output_settings::save_settings()
{
	win_spout_config *config = win_spout_config::get();
	config->auto_start = ui->checkBox_auto->isChecked();
	config->spout_output_name = ui->lineEdit_spoutname->text();
	win_spout_config::get()->save();
}

win_spout_output_settings::~win_spout_output_settings()
{
	save_settings();
	delete ui;
}

void win_spout_output_settings::closeEvent(QCloseEvent *event)
{
	save_settings();
	QDialog::closeEvent(event);
}

// reset modal on every explicit hide path (toggle-hide, X-close, Escape/reject), so a hidden dialog never stays modal and blocks the main window's tray Hide action.
//Skip spontaneous hides: this dialog is an owned top-level window of the main window, so Windows auto-hides it when the main window is minimized (and auto-shows it again on restore, bypassing toggle_show_hide()); clearing modal on that spontaneous hide would leave the restored dialog non-modal.
void win_spout_output_settings::hideEvent(QHideEvent *event)
{
	QDialog::hideEvent(event);
	if (!event->spontaneous())
		setModal(false);
}

void win_spout_output_settings::toggle_show_hide()
{
	// only modal while shown; hideEvent() resets it back to non-modal once hidden
	if (!isVisible()) {
		setModal(true);
		setVisible(true);
	} else {
		setVisible(false);
	}
}

void win_spout_output_settings::on_start()
{
	m_autoStartHandled = true;
	QByteArray spout_output_name = ui->lineEdit_spoutname->text().toUtf8();
	save_settings();
	// only flip the buttons to "started" when the output actually started
	bool started = spout_output_start(spout_output_name);
	if (!started) {
		PLS_WARN(SPOUT_LOG_MODULE, "Spout output failed to start from settings dialog");
	}
	set_started_button_state(!started);
}

void win_spout_output_settings::on_stop()
{
	// A manual stop must also cancel an auto-start already queued at startup.
	m_autoStartHandled = true;
	set_started_button_state(true);
	spout_output_stop();
}

void win_spout_output_settings::set_started_button_state(bool started)
{
	ui->pushButton_start->setEnabled(started);
	ui->pushButton_stop->setEnabled(!started);
}
