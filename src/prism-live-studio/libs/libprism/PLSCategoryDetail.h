/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QFrame>
#include <memory>

#include "libprism-globals.h"

class QLabel;
class QPixmap;
class QToolButton;
namespace Ui {
class PLSCategoryDetail;
}

class LIBPRISM_API PLSCategoryDetail : public QFrame {
	Q_OBJECT

public:
	static constexpr int DetailHeight = 64;
	static constexpr int CoverSize = 48;

	explicit PLSCategoryDetail(QWidget *parent = nullptr);
	~PLSCategoryDetail() override;
	QLabel *coverLabel() const;
	QLabel *nameLabel() const;
	QToolButton *removeButton() const;
	void setCategoryName(const QString &categoryName);
	static QPixmap circularPixmap(const QPixmap &source, const QSize &size);

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	std::unique_ptr<Ui::PLSCategoryDetail> m_ui;
};
