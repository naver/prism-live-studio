/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef GLOBALDOCKSTATEHELPER_H
#define GLOBALDOCKSTATEHELPER_H

class GlobalDockStateHelper final {
public:
	void markAppStartupFinished();
	bool isAppStartup() const;
	bool beginInitialization();
	bool isCurrentInitializationFromAppStartup() const;
	void finishInitialization();

	void restoreState();
	void saveState();

private:
	bool m_isAppStartup = true;
	bool m_currentInitFromAppStartup = false;
};

#endif // GLOBALDOCKSTATEHELPER_H
