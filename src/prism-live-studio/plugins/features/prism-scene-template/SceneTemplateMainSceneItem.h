/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once
#include <QWidget>
#include <QTimer>
#include "SceneTemplateModel.h"

QT_BEGIN_NAMESPACE
namespace Ui {
class SceneTemplateMainSceneItem;
}
QT_END_NAMESPACE

class SceneInstallButton;

// Port of PLSSceneTemplateMainSceneItem: a card widget showing a scene template thumbnail and hover actions.
class SceneTemplateMainSceneItem : public QWidget {
	Q_OBJECT

public:
	explicit SceneTemplateMainSceneItem(QWidget *parent = nullptr);
	~SceneTemplateMainSceneItem() override;

	void updateUI(const SceneTemplateItem &model);
	void resetVisualState();
	const SceneTemplateItem &getItem() const { return m_item; }

signals:
	void installRequested(const SceneTemplateItem &item, SceneInstallButton *button);
	void detailRequested(const SceneTemplateItem &item);

protected:
	void enterEvent(QEnterEvent *event) override;
	void leaveEvent(QEvent *event) override;
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	void checkMouseEnterEvent();
	void checkMouseLeaveEvent();
	void showHoverUI();
	void performMouseLeaveEvent();
	void emitDetailRequestedIfReady();

	Ui::SceneTemplateMainSceneItem *ui;
	SceneTemplateItem m_item;
	bool m_hoverEnter = false;
	QTimer m_checkMouseLeaveTimer;
};
