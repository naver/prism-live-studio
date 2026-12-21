/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef PLSRESOLUTIONGUIDEITEM_H
#define PLSRESOLUTIONGUIDEITEM_H

#include <QFrame>
#include <QString>
#include <QVariantMap>

#include <memory>

namespace Ui {
class PLSResolutionGuideItem;
}

class PLSResolutionGuideItem : public QFrame {
	Q_OBJECT

public:
	explicit PLSResolutionGuideItem(QWidget *parent = nullptr);
	~PLSResolutionGuideItem() override;
	void initialize(const QVariantMap &data);
	int recommendedOutputWidth() const;
	void setRecommendedOutputWidth(int width);

private:
	QString localizedDescription(const QVariantMap &data) const;

	std::unique_ptr<Ui::PLSResolutionGuideItem> ui;
};

#endif // PLSRESOLUTIONGUIDEITEM_H
