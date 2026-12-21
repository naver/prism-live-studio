/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once
#include <QObject>

class QListWidget;

class SourceSelectReorder : public QObject {
	Q_OBJECT

public:
	explicit SourceSelectReorder(QObject *parent = nullptr);

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	void ReorderSourceTypeList(QListWidget *list);
};
