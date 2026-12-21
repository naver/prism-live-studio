/**
 * Copyright Off World Live Ltd (https://offworld.live), 2019-2021
 *
 * and licenced under the GPL v2 (https://www.gnu.org/licenses/old-licenses/gpl-2.0.en.html)
 *
 * Many thanks to authors of https://github.com/baffler/OBS-OpenVR-Input-Plugin which
 * was used as guidance to working with the OBS Studio APIs
 */

#ifndef WINSPOUTOUTSETTINGS_H
#define WINSPOUTOUTSETTINGS_H

#include <QDialog>
#include "ui_win-spout-output-settings.h"

class win_spout_output_settings : public QDialog {
	Q_OBJECT

public:
	explicit win_spout_output_settings(QWidget *parent = 0);
	~win_spout_output_settings();
	void set_started_button_state(bool started);
	void toggle_show_hide();
	void startAutomatically();

	// save setting in shutdown
	void save_settings();

protected:
	void closeEvent(QCloseEvent *event) override;
	void hideEvent(QHideEvent *event) override;

private Q_SLOTS:
	void on_start();
	void on_stop();

private:
	Ui::win_spout_output_settings *ui;
	bool m_autoStartHandled = false;
	// save setting in shutdown
	//void save_settings();
};

#endif // WINSPOUTOUTSETTINGS_H
