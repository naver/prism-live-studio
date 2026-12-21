/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PRISM_TWITCH_CLASSIFICATION_TOOL_BUTTON_H
#define PRISM_TWITCH_CLASSIFICATION_TOOL_BUTTON_H

#include <QComboBox>

class QMouseEvent;

class TwitchClassificationToolButton final : public QComboBox {
	Q_OBJECT

public:
	using QComboBox::QComboBox;

	void setText(const QString &text);

signals:
	void clicked();

protected:
	void mousePressEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void paintEvent(QPaintEvent *event) override;

private:
	bool m_pressed = false;
};

#endif // PRISM_TWITCH_CLASSIFICATION_TOOL_BUTTON_H
