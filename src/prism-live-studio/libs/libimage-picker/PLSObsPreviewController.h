/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QObject>
#include <QPointer>

#include <mutex>

#include <obs.hpp>

class QWidget;

class PLSObsPreviewController : public QObject {
public:
	explicit PLSObsPreviewController(QWidget *previewWidget);
	~PLSObsPreviewController() override;

	void setSource(obs_source_t *source);
	void clearSource();
	void destroyDisplay();

protected:
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	void createDisplay();
	void resizeDisplay();
	static void drawPreview(void *data, uint32_t width, uint32_t height);

	QPointer<QWidget> m_previewWidget;
	obs_display_t *m_display = nullptr;
	OBSWeakSource m_source;
	std::mutex m_sourceMutex;
};
