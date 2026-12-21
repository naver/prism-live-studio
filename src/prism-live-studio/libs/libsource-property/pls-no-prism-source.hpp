/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

/*
 * libsource-property — PLSNoPrismSource
 *
 * Empty-state page shown when a source type has no instance in the scene.
 * The controls live in ui/noPrismSource.ui and are exposed for the owning
 * source-property dialog to localize and connect them.
 */

#pragma once

#include "source-property-export.h"

#include <QLabel>
#include <QPushButton>
#include <QWidget>

namespace Ui {
class PLSNoPrismSource;
}

class LIBSOURCE_PROPERTY_API PLSNoPrismSource : public QWidget {
	Q_OBJECT
public:
	explicit PLSNoPrismSource(QWidget *parent = nullptr);
	~PLSNoPrismSource() override;

	QLabel *emptyStateLabel() const;
	QPushButton *addPrismSourceButton() const;

private:
	Ui::PLSNoPrismSource *ui = nullptr;
};
