/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QFrame>
#include <memory>

#include "libprism-globals.h"

class QListView;
class QLineEdit;
namespace Ui {
class PLSCategoryPopup;
}

class LIBPRISM_API PLSCategoryPopup : public QFrame {
	Q_OBJECT

public:
	enum DataRole {
		CategoryIdRole = Qt::UserRole + 1,
		CategoryNameRole,
		CategoryBoxArtUrlRole,
		CategoryEmptyRole,
	};
	static constexpr int ItemHeight = 64;
	static constexpr int ItemSpacing = 4;
	static constexpr int PopupMargin = 7;
	static constexpr int CoverSize = 48;

	explicit PLSCategoryPopup(QWidget *parent = nullptr, Qt::WindowFlags flags = {});
	~PLSCategoryPopup() override;
	QListView *resultsView() const;
	void showFor(QLineEdit *search);
	static int resultsHeight(int rows);

private:
	std::unique_ptr<Ui::PLSCategoryPopup> m_ui;
};
