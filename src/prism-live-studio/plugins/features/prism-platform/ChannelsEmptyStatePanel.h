/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef CHANNELSEMPTYSTATEPANEL_H
#define CHANNELSEMPTYSTATEPANEL_H

#include <QFrame>
#include <QPixmap>
#include <QVector>
#include <memory>

#include <ILivePlatform.h>

#include "PlatformCatalog.h"

class QResizeEvent;
class QLabel;
class QToolButton;

namespace Ui {
class ChannelsEmptyStatePanel;
}

class ChannelsEmptyStatePanel : public QFrame {
	Q_OBJECT

public:
	explicit ChannelsEmptyStatePanel(QWidget *parent = nullptr);
	~ChannelsEmptyStatePanel() override;

	void setPlatforms(const pls::ILivePlatforms &platforms);
	void ensureUiBuilt();

signals:
	void loginRequested(pls::ILivePlatformPtr platform);
	void customRtmpRequested(QJsonObject raw);

protected:
	void showEvent(QShowEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	static constexpr int kMinCardWidth = 130;
	static constexpr int kMaxCardWidth = 210;
	// Card-to-card gap, shared by the fit calculation and the actual grid layout.
	static constexpr int kCardGap = 6;

	void buildUi();
	void populateEntries();
	void refreshThemeResources();
	void updateResponsiveColumns();
	void rebuildGrid(int columns, int available);

	std::unique_ptr<Ui::ChannelsEmptyStatePanel> ui;
	QPixmap m_plusIconPixmap;
	pls::ILivePlatforms m_platforms;
	QVector<PlatformCatalog::ResolvedEntry> m_entries;
	QVector<QToolButton *> m_cardButtons;
	int m_currentColumns = 0;
	int m_currentAvailableWidth = 0;
	int m_currentTargetColWidth = kMinCardWidth;
	bool m_uiBuilt = false;
	bool m_platformsDirty = true;
};

#endif // CHANNELSEMPTYSTATEPANEL_H
