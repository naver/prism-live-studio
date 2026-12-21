/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include "source-property-export.h"

#include <QWidget>

#include <memory>
#include <atomic>

class QLabel;
class PLSLoadingAnimation;
class QHideEvent;
class QShowEvent;

class LIBSOURCE_PROPERTY_API SPLoadingOverlay : public QWidget {
	Q_OBJECT
public:
	explicit SPLoadingOverlay(QWidget *parent = nullptr, int iconSize = 22);
	explicit SPLoadingOverlay(QWidget *parent, int iconSize, bool showLoadingText, bool followTheme = true);
	~SPLoadingOverlay() override;

	void startLoading();
	void stopLoading();

protected:
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;

private:
	QLabel *m_loadingIcon = nullptr;
	QLabel *m_loadingText = nullptr;
	std::unique_ptr<PLSLoadingAnimation> m_loadingAnimation;
	int m_iconSize = 22;
	bool m_followTheme = true;

	std::atomic<bool> m_isLoading = false;
};
