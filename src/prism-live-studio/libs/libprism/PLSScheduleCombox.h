/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QComboBox>

#include "PLSScheduleComboxMenu.h"
#include "libprism-globals.h"

class QLabel;
class QHBoxLayout;
class QTimer;
class QMouseEvent;
class QPaintEvent;

class LIBPRISM_API PLSScheduleCombox : public QComboBox {
	Q_OBJECT

public:
	explicit PLSScheduleCombox(QWidget *parent = nullptr);

	void setText(const QString &text) { updateTitle(text); }
	QString getText() const { return m_titleString; }
	void setConfig(const PLSScheduleComboxConfig &config);
	void showScheduleMenu(const std::vector<PLSScheComboxItemData> &datas);
	void hideScheduleMenu();
	bool getMenuHide() const;
	void setButtonEnable(bool enable);

	void setupButton(const QString &title, const QString &time, bool showIcon);
	void setupButton(const QString &title, const QString &time = {});
	void setupButton(const PLSScheComboxItemData &data);
	void updateTitle(const QString &title);

signals:
	void pressed();
	void menuItemClicked(const QString &selectData);
	void menuItemDataClicked(const PLSScheComboxItemData &data);
	void menuItemExpired(std::vector<QString> ids);

protected:
	void mousePressEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void paintEvent(QPaintEvent *event) override;
	void enterEvent(QEnterEvent *event) override;
	void leaveEvent(QEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;

private slots:
	void updateDetailLabel();

private:
	enum class ButtonState { Normal, Hover, Open, Disabled };

	void setupTimer();
	void updateStyle(ButtonState state);

	PLSScheduleComboxMenu *m_scheduleMenu = nullptr;
	QHBoxLayout *m_buttonLayout = nullptr;
	QLabel *m_detailLabel = nullptr;
	QLabel *m_iconLabel = nullptr;
	QLabel *m_titleLabel = nullptr;
	QLabel *m_dropLabel = nullptr;
	QTimer *m_leftTimer = nullptr;
	QString m_titleString;
	bool m_pressed = false;
	PLSScheduleComboxConfig m_config;
	PLSScheComboxItemData m_showData;
};
