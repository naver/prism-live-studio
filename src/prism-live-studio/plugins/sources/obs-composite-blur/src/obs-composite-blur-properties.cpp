// Derived from https://github.com/FiniteSingularity/obs-composite-blur, Copyright (C) FiniteSingularity, GPL-2.0

#include <obs-module.h>
#include <obs.hpp>

#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QEvent>
#include <QFormLayout>
#include <QLabel>
#include <QListWidget>
#include <QWidget>

Q_DECLARE_METATYPE(OBSSource)

namespace {

bool isCompositeBlurProperties(QWidget *container)
{
	auto *window = container->window();
	if (!window || !window->inherits("OBSBasicFilters"))
		return false;

	auto *filters = window->findChild<QListWidget *>(
		QStringLiteral("effectFilters"));
	auto *item = filters ? filters->currentItem() : nullptr;
	if (!item)
		return false;

	const OBSSource filter = item->data(Qt::UserRole).value<OBSSource>();
	return filter && QString::fromUtf8(obs_source_get_id(filter)) ==
				 QStringLiteral("obs_composite_blur");
}

class CompositeBlurPropertiesEventFilter : public QObject {
public:
	bool eventFilter(QObject *watched, QEvent *event) override
	{
		if (event->type() != QEvent::Show || !watched->isWidgetType())
			return false;

		auto *container = static_cast<QWidget *>(watched);
		if (container->objectName() !=
		    QStringLiteral("PropertiesContainer"))
			return false;
		if (!isCompositeBlurProperties(container))
			return false;

		auto *layout = qobject_cast<QFormLayout *>(container->layout());
		if (!layout)
			return false;

		const QString backgroundText = QString::fromUtf8(
			obs_module_text("CompositeBlurFilter.Background"));

		for (int row = 0; row < layout->rowCount(); ++row) {
			auto *labelItem =
				layout->itemAt(row, QFormLayout::LabelRole);
			auto *label = labelItem ? qobject_cast<QLabel *>(
							  labelItem->widget())
						: nullptr;
			if (!label || label->text() != backgroundText)
				continue;

			auto *fieldItem =
				layout->itemAt(row, QFormLayout::FieldRole);
			auto *background =
				fieldItem ? qobject_cast<QComboBox *>(
						    fieldItem->widget())
					  : nullptr;
			if (!background)
				return false;

			// Long source names must not squeeze translated form labels.
			auto sizePolicy = background->sizePolicy();
			sizePolicy.setHorizontalPolicy(QSizePolicy::Ignored);
			background->setSizePolicy(sizePolicy);
			break;
		}
		return false;
	}
};

CompositeBlurPropertiesEventFilter propertiesEventFilter;

} // namespace

extern "C" void composite_blur_install_properties_event_filter(void)
{
	if (auto *app =
		    qobject_cast<QApplication *>(QCoreApplication::instance()))
		app->installEventFilter(&propertiesEventFilter);
}

extern "C" void composite_blur_remove_properties_event_filter(void)
{
	if (auto *app =
		    qobject_cast<QApplication *>(QCoreApplication::instance()))
		app->removeEventFilter(&propertiesEventFilter);
}
