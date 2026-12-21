/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSScheduleCombox.h"

#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QMetaObject>
#include <QPixmap>
#include <QPointer>
#include <QStyleOptionComboBox>
#include <QStylePainter>
#include <QResizeEvent>
#include <QTimer>
#include <QWidget>

#include <libprism.h>
#include <libutils-api.h>

#include "InstanceManager.h"
#include "IOBSThemeAPI.h"

PLSScheduleCombox::PLSScheduleCombox(QWidget *parent) : QComboBox(parent)
{
	pls_use_common_css(this, {QStringLiteral("Components"), QStringLiteral("PLSScheduleCombox")});

	auto *outerLayout = new QHBoxLayout(this);
	outerLayout->setContentsMargins(0, 0, 0, 0);
	outerLayout->setSpacing(0);

	auto *buttonContent = new QWidget(this);
	buttonContent->setObjectName(QStringLiteral("scheduleContentWidget"));
	outerLayout->addWidget(buttonContent, 1);

	m_buttonLayout = new QHBoxLayout(buttonContent);
	m_buttonLayout->setContentsMargins(0, 0, 1, 0);
	m_buttonLayout->setSpacing(0);

	auto *leadingSpacer = new QLabel(buttonContent);
	leadingSpacer->setObjectName(QStringLiteral("scheduleLabel1"));
	m_buttonLayout->addWidget(leadingSpacer);

	m_titleLabel = new QLabel(buttonContent);
	m_titleLabel->setObjectName(QStringLiteral("scheduletTitleLabel"));
	m_titleLabel->setTextFormat(Qt::PlainText);
	m_titleLabel->setTextInteractionFlags(Qt::NoTextInteraction);
	m_buttonLayout->addWidget(m_titleLabel);

	m_iconLabel = new QLabel(buttonContent);
	m_iconLabel->setObjectName(QStringLiteral("scheduleIconLabel"));
	auto iconPolicy = m_iconLabel->sizePolicy();
	iconPolicy.setRetainSizeWhenHidden(false);
	m_iconLabel->setSizePolicy(iconPolicy);
	m_iconLabel->hide();
	m_buttonLayout->addWidget(m_iconLabel);

	m_buttonLayout->addStretch();

	m_detailLabel = new QLabel(buttonContent);
	m_detailLabel->setObjectName(QStringLiteral("scheduletDetailLabel"));
	m_detailLabel->setContentsMargins(0, 0, 8, 0);
	m_buttonLayout->addWidget(m_detailLabel);

	m_dropLabel = new QLabel(buttonContent);
	m_dropLabel->setObjectName(QStringLiteral("dropLabel"));
	m_dropLabel->setAlignment(Qt::AlignCenter);
	// The arrow pixmap is set in updateStyle() from the active OBS theme.
	m_buttonLayout->addWidget(m_dropLabel);

	m_scheduleMenu = new PLSScheduleComboxMenu(this);
	setupTimer();
	updateStyle(ButtonState::Normal);

	connect(m_scheduleMenu, &PLSScheduleComboxMenu::scheduleItemClicked, this, [this](const QString &id) {
		emit menuItemClicked(id);
		m_scheduleMenu->hide();
	});
	connect(m_scheduleMenu, &PLSScheduleComboxMenu::scheduleItemDataClicked, this, [this](const PLSScheComboxItemData &data) {
		emit menuItemDataClicked(data);
		m_scheduleMenu->hide();
	});
	connect(m_scheduleMenu, &PLSScheduleComboxMenu::scheduleItemExpired, this, &PLSScheduleCombox::menuItemExpired);
	connect(m_scheduleMenu, &QMenu::aboutToHide, this, [this]() { updateStyle(ButtonState::Normal); });
	connect(m_scheduleMenu, &QMenu::aboutToShow, this, [this]() { updateStyle(ButtonState::Open); });

	pls_uistep_custom(this, QStringLiteral("pressed"), QStringLiteral("Click"));
	pls_uistep_custom(this, QStringLiteral("menuItemDataClicked"), QStringLiteral("Switch"));
}

void PLSScheduleCombox::mousePressEvent(QMouseEvent *event)
{
	if (event->button() == Qt::LeftButton) {
		m_pressed = true;
		update();
		event->accept();
		emit pressed();
		return;
	}
	QComboBox::mousePressEvent(event);
}

void PLSScheduleCombox::mouseReleaseEvent(QMouseEvent *event)
{
	if (event->button() == Qt::LeftButton) {
		m_pressed = false;
		update();
		event->accept();
		return;
	}
	QComboBox::mouseReleaseEvent(event);
}

void PLSScheduleCombox::paintEvent(QPaintEvent *)
{
	QStylePainter painter(this);
	QStyleOptionComboBox option;
	initStyleOption(&option);
	option.currentText.clear();
	if (m_pressed || property("type").toString() == QStringLiteral("Ty_On"))
		option.state |= QStyle::State_Sunken | QStyle::State_On;

	painter.drawComplexControl(QStyle::CC_ComboBox, option);
}

void PLSScheduleCombox::setConfig(const PLSScheduleComboxConfig &config)
{
	m_config = config;
	m_scheduleMenu->setConfig(m_config);
}

void PLSScheduleCombox::setupTimer()
{
	m_leftTimer = new QTimer(this);
	m_leftTimer->setInterval(1000);
	connect(m_leftTimer, &QTimer::timeout, this, &PLSScheduleCombox::updateDetailLabel);
}

void PLSScheduleCombox::updateDetailLabel()
{
	if (!m_showData.needShowTimeLeftTimer) {
		m_detailLabel->setText(m_showData.time);
		m_leftTimer->stop();
		return;
	}

	bool willDelete = false;
	m_detailLabel->setText(m_scheduleMenu->getDetailTime(m_showData, willDelete));
	if (willDelete)
		m_leftTimer->stop();
}

void PLSScheduleCombox::enterEvent(QEnterEvent *event)
{
	if (m_scheduleMenu->isHidden())
		updateStyle(ButtonState::Hover);
	QComboBox::enterEvent(event);
}

void PLSScheduleCombox::leaveEvent(QEvent *event)
{
	if (m_scheduleMenu->isHidden())
		updateStyle(ButtonState::Normal);
	QComboBox::leaveEvent(event);
}

void PLSScheduleCombox::resizeEvent(QResizeEvent *event)
{
	QComboBox::resizeEvent(event);
	QMetaObject::invokeMethod(this, [this, guard = QPointer(this)]() { if (guard) updateTitle(m_titleString); }, Qt::QueuedConnection);
}

void PLSScheduleCombox::showScheduleMenu(const std::vector<PLSScheComboxItemData> &datas)
{
	m_scheduleMenu->setupDatas(datas, width());
	if (!m_scheduleMenu->isHidden())
		return;

	updateStyle(ButtonState::Open);
	m_scheduleMenu->show();
	m_scheduleMenu->setHeightAfterShow(width());
	m_scheduleMenu->move(mapToGlobal(QPoint(0, height())));
}

void PLSScheduleCombox::hideScheduleMenu()
{
	if (m_scheduleMenu)
		m_scheduleMenu->hide();
}

bool PLSScheduleCombox::getMenuHide() const
{
	return !m_scheduleMenu || m_scheduleMenu->isHidden();
}

void PLSScheduleCombox::setupButton(const QString &title, const QString &time, bool showIcon)
{
	m_detailLabel->setText(time);
	m_iconLabel->setVisible(showIcon);
	updateTitle(title);
	QMetaObject::invokeMethod(this, [this]() { updateTitle(m_titleString); }, Qt::QueuedConnection);
}

void PLSScheduleCombox::setupButton(const QString &title, const QString &time)
{
	setupButton(title, time, false);
}

void PLSScheduleCombox::setupButton(const PLSScheComboxItemData &data)
{
	m_leftTimer->stop();
	m_showData = data;
	m_iconLabel->setVisible(data.showIcon);

	if (data.type != PLSScheComboxItemType::Ty_Schedule || !data.needShowTimeLeftTimer) {
		setupButton(data.title, data.time, data.showIcon);
		return;
	}

	bool willDelete = false;
	setupButton(data.title, m_scheduleMenu->getDetailTime(data, willDelete), data.showIcon);
	if (!willDelete)
		m_leftTimer->start();
}

void PLSScheduleCombox::updateTitle(const QString &title)
{
	m_titleString = title;
	const int dropWidth = 20;
	m_dropLabel->setFixedWidth(dropWidth);
	int labelWidth = width() - m_dropLabel->sizeHint().width() - 15;

	if (!m_detailLabel->text().isEmpty())
		labelWidth -= QFontMetrics(m_detailLabel->font()).horizontalAdvance(m_detailLabel->text());

	labelWidth = qMax(0, labelWidth);
	m_titleLabel->setMinimumWidth(0);
	m_titleLabel->setMaximumWidth(labelWidth);
	m_titleLabel->setText(QFontMetrics(m_titleLabel->font()).elidedText(title, Qt::ElideRight, labelWidth));
}

void PLSScheduleCombox::setButtonEnable(bool enable)
{
	setEnabled(enable);
	updateStyle(enable ? ButtonState::Normal : ButtonState::Disabled);
}

void PLSScheduleCombox::updateStyle(ButtonState state)
{
	if (!isEnabled())
		state = ButtonState::Disabled;

	const char *value = "Ty_Normal";
	switch (state) {
	case ButtonState::Hover:
		value = "Ty_Hover";
		break;
	case ButtonState::Open:
		value = "Ty_On";
		break;
	case ButtonState::Disabled:
		value = "Ty_Disabled";
		break;
	case ButtonState::Normal:
		break;
	}
	pls_flush_style_recursively(this, "type", QString::fromLatin1(value), 1);

	// Use the same collapse arrow as the category combobox — loaded from the OBS theme.
	auto theme = pls_query_instance<pls::IOBSThemeAPI>(pls::IID::OBSThemeAPI);
	bool light = theme && theme->isLight();
	QString iconPath = QStringLiteral("obs-studio/themes/%1/collapse.svg")
				   .arg(light ? QStringLiteral("Light") : QStringLiteral("Dark"));
	QPixmap px(pls_get_app_data_path_pn(iconPath));
	if (!px.isNull()) {
		m_dropLabel->setPixmap(px.scaled(16, 16, Qt::KeepAspectRatio, Qt::SmoothTransformation));
	}
}
