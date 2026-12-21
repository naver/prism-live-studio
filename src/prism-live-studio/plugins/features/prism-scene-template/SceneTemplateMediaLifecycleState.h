/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

class SceneTemplateMediaLifecycleState {
public:
	bool beginShutdown()
	{
		if (m_shuttingDown)
			return false;
		m_shuttingDown = true;
		return true;
	}

	bool isShuttingDown() const { return m_shuttingDown; }

private:
	bool m_shuttingDown = false;
};
