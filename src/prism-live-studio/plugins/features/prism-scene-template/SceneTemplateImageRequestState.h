/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>

#include <utility>

struct SceneTemplateImageLoadCompletion {
	bool shouldApply = false;
	bool hasImage = false;
};

inline SceneTemplateImageLoadCompletion sceneTemplateImageLoadCompletion(const QString &requestedPath, const QString &currentPath, bool viewAlive, bool imageDecoded)
{
	if (!viewAlive || requestedPath != currentPath)
		return {};

	return {true, imageDecoded};
}

class SceneTemplateImageRequestState {
public:
	// Returns true only when the caller should start a worker for this path.
	bool addView(const QString &path, QObject *view)
	{
		if (path.isEmpty() || !view)
			return false;

		const QPointer<QObject> viewPointer(view);
		auto it = m_viewsByPath.find(path);
		if (it == m_viewsByPath.end()) {
			m_viewsByPath.insert(path, {viewPointer});
			return true;
		}

		if (!it.value().contains(viewPointer))
			it.value().append(viewPointer);
		return false;
	}

	QList<QPointer<QObject>> takeViews(const QString &path)
	{
		auto it = m_viewsByPath.find(path);
		if (it == m_viewsByPath.end())
			return {};

		auto views = std::move(it.value());
		m_viewsByPath.erase(it);
		return views;
	}

private:
	QHash<QString, QList<QPointer<QObject>>> m_viewsByPath;
};
