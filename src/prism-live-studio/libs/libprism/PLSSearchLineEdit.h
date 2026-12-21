/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLSSEARCHLINEEDIT_H
#define PLSSEARCHLINEEDIT_H

#include <QLineEdit>
#include "libprism-globals.h"

class QHBoxLayout;
class QKeyEvent;
class QToolButton;

class LIBPRISM_API PLSSearchLineEdit : public QLineEdit {
	Q_OBJECT

public:
	enum class SearchButtonPosition {
		Left,
		Right,
	};
	Q_ENUM(SearchButtonPosition)

	explicit PLSSearchLineEdit(QWidget *parent = nullptr);
	~PLSSearchLineEdit() override = default;

	void setSearchButtonPosition(SearchButtonPosition position);
	SearchButtonPosition searchButtonPosition() const noexcept;

signals:
	void searchTriggered(const QString &text);

protected:
	void keyPressEvent(QKeyEvent *event) override;
	void keyReleaseEvent(QKeyEvent *event) override;

private:
	void rebuildButtonLayout();
	void updateClearButton();
	void updateTextMargins();

	QHBoxLayout *m_buttonLayout = nullptr;
	QToolButton *m_searchButton = nullptr;
	QToolButton *m_clearButton = nullptr;
	SearchButtonPosition m_searchButtonPosition = SearchButtonPosition::Left;
};

#endif // PLSSEARCHLINEEDIT_H
