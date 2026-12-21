/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once
#include <QObject>
#include <QMetaObject>
#include <QtCore/qnamespace.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <map>
#include "interaction_delegate.h"
#include "interaction_def.h"

struct BrowserSource;
class InteractionDelegate;
void BeginInteractionShutdown();
bool IsInteractionShutdownInProgress();

class InteractionManager : public QObject {
	Q_OBJECT

protected:
	InteractionManager();

public:
	static InteractionManager *Instance();

	virtual ~InteractionManager();

	void OnModuleLoad();
	void OnModuleUnload();
	void OnSourceCreated(const std::shared_ptr<InteractionDelegate> &src);
	void OnSourceDeleted(InteractionDelegate *src);
	void RequestHideInteraction(SOURCE_HANDLE hdl);
	void HideAllInteractionsExcept(InteractionDelegate *current);
	void ShutdownAllInteractions();
	bool EffectiveDarkMode() const;
	void UpdateEffectiveDarkMode(Qt::ColorScheme system_color_scheme);

public slots:
	void OnHideInteractionSlot(SOURCE_HANDLE hdl);

private:
	void RefreshInteractionDarkMode(bool dark_mode);

	// here we should not save shared-ptr
	std::map<SOURCE_HANDLE, std::weak_ptr<InteractionDelegate>> source_list;
	std::mutex source_lock;
	std::atomic_bool effective_dark_mode = false;
	QMetaObject::Connection system_color_scheme_connection;
};
