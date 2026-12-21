/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "SourceSelectReorder.h"
#include "SourceListOrder.h"
#include "pls-prism-data.h"

#include <QEvent>
#include <QLabel>
#include <QListWidget>

#include <deque>
#include <unordered_map>

namespace {

// Defined in OBSBasicSourceSelect.cpp: "constexpr int kUnversionedIdRole = Qt::UserRole + 1;"
constexpr int kUnversionedIdRole = Qt::UserRole + 1;
// Defined in OBSBasicSourceSelect.cpp: "constexpr QStringView kRecentTypeId = u"_recent";"
const char kRecentId[] = "_recent";
// Defined in obs: object name of obs OBSBasicSourceSelect
const char kDialogObjectName[] = "OBSBasicSourceSelect";
// Defined in obs: object name of QListWidget in obs OBSBasicSourceSelect
const char kListObjectName[] = "sourceTypeList";

// only do reorder once for one instance of OBSBasicSourceSelect
const char kReorderedPropertyName[] = "prismSourceListReordered";

void AddHeaderItem(QListWidget *list, const QString &text)
{
	QListWidgetItem *item = new QListWidgetItem();
	item->setFlags(item->flags() & ~Qt::ItemIsEnabled & ~Qt::ItemIsSelectable);
	list->addItem(item);

	QLabel *label = new QLabel(text);
	label->setObjectName("prismAddSourceTitle");

	label->setIndent(0);
	label->setStyleSheet(QStringLiteral("#prismAddSourceTitle {"
					    "font-size: 12pt;"
					    "font-weight: bold;"
					    "padding: 0px;"
					    "padding-left: 2px;"
					    "margin: 0px;"
					    "border: none;"
					    "}"));

	list->setItemWidget(item, label);
}

} // namespace

SourceSelectReorder::SourceSelectReorder(QObject *parent) : QObject(parent) {}

bool SourceSelectReorder::eventFilter(QObject *watched, QEvent *event)
{
	if (watched && event->type() == QEvent::Show && watched->objectName() == QLatin1String(kDialogObjectName)) {
		if (!watched->property(kReorderedPropertyName).toBool()) {
			watched->setProperty(kReorderedPropertyName, true);

			if (auto *list = watched->findChild<QListWidget *>(QLatin1String(kListObjectName))) {
				ReorderSourceTypeList(list);
			}
		}
	}

	return QObject::eventFilter(watched, event);
}

void SourceSelectReorder::ReorderSourceTypeList(QListWidget *list)
{
	const QSignalBlocker blocker(list);

	std::vector<QListWidgetItem *> originalItems;
	originalItems.reserve(static_cast<size_t>(list->count()));

	std::vector<std::string> originalIds;
	originalIds.reserve(static_cast<size_t>(list->count()));

	while (list->count() > 0) {
		QListWidgetItem *item = list->takeItem(0);
		std::string id = item->data(kUnversionedIdRole).toString().toStdString();
		originalItems.push_back(item);
		originalIds.push_back(id);
	}

	const std::vector<SourceListEntry> order = ComputeSourceListOrder(originalIds, kRecentId);

	std::unordered_map<std::string, std::deque<QListWidgetItem *>> itemsById;
	for (size_t i = 0; i < originalItems.size(); ++i) {
		itemsById[originalIds[i]].push_back(originalItems[i]);
	}

	QListWidgetItem *recentItem = nullptr;

	for (const SourceListEntry &entry : order) {
		switch (entry.kind) {
		case SourceListEntryKind::Item: {
			auto it = itemsById.find(entry.id);
			if (it == itemsById.end() || it->second.empty()) {
				break;
			}

			QListWidgetItem *item = it->second.front();
			it->second.pop_front();
			list->addItem(item);

			if (entry.id == kRecentId) {
				recentItem = item;
			}
			break;
		}
		case SourceListEntryKind::PrismHeader: {
			QString title = QString::fromUtf8(pls_get_prism_text("addsource.title.prism.source"));
			AddHeaderItem(list, title);
			break;
		}
		case SourceListEntryKind::ObsHeader: {
			QString title = QString::fromUtf8(pls_get_prism_text("addsource.title.obs.source"));
			AddHeaderItem(list, title);
			break;
		}
		}
	}

	if (recentItem) {
		list->setCurrentItem(recentItem);
	}
}
