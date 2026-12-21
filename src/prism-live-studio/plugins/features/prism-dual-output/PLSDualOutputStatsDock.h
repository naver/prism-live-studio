/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <cstdint>
#include <memory>

#include <QFrame>
#include <QPointer>

#include "PLSVerticalStreamStatsSource.h"

class QGridLayout;
class QLabel;
class QPushButton;
class QScrollArea;
class QStackedLayout;
class QTimer;
class QWidget;

// Content of the Vertical Stats dock: the vertical
// canvas's performance stats on top and a single "Vertical Stream" output row
// below. Refresh cadence, status colors, error thresholds and the Reset button
// mirror OBS Statistics (frontend/widgets/OBSBasicStats.cpp); the
// Recording row, CPU/disk/memory and Service/Resolution lines are intentionally
// absent.
class PLSDualOutputStatsDock : public QFrame {
	Q_OBJECT

public:
	explicit PLSDualOutputStatsDock(QWidget *parent = nullptr);

	QSize sizeHint() const override;
	QSize minimumSizeHint() const override;
	void setDualOutputEnabled(bool enabled);

public slots:
	// OBS Statistics Reset semantics: re-baseline every counter the percentages /
	// deltas derive from, restart the tick immediately, and drop the retained
	// end-of-live snapshot (an inactive row returns to zeros).
	void resetStats();

protected:
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;

private:
	void buildLayout();
	void updateStats();
	void updateTopStats();
	void updateOutputRow();
	void displayLiveSnapshot(const PLSVerticalStreamSnapshot &snapshot, uint64_t now);
	void displayPreLiveZeros();
	// Figma (node 2394-298846): at/above the default width the two top stats
	// sit in one row with 16px spacing; at the minimum width they stack into
	// a single column.
	void applyStatsLayoutMode(bool wide);
	void computeLayoutMetrics();

	struct StatsEntry {
		QPointer<QLabel> name;
		QPointer<QLabel> value;
	};

	QLabel *m_fpsValue = nullptr;
	QLabel *m_skippedFramesValue = nullptr;
	QLabel *m_outputNameValue = nullptr;
	QLabel *m_statusValue = nullptr;
	QLabel *m_droppedFramesValue = nullptr;
	QLabel *m_totalDataValue = nullptr;
	QLabel *m_bitrateValue = nullptr;

	QPointer<QPushButton> m_resetButton;
	QPointer<QScrollArea> m_scrollArea;
	QStackedLayout *m_contentStack = nullptr;
	QWidget *m_statsPage = nullptr;
	QGridLayout *m_topStatsLayout = nullptr;
	QGridLayout *m_outputTableLayout = nullptr;
	StatsEntry m_statsEntries[2];
	QTimer *m_timer = nullptr;
	bool m_dualOutputEnabled = false;

	// Live output statistics provider (swap seam - default mirrors the main
	// stream until the streaming side exposes the vertical output).
	std::unique_ptr<PLSVerticalStreamStatsSource> m_statsSource;

	// Responsive top section. Metrics are theme/font dependent, so they are
	// measured once after construction, never hardcoded.
	bool m_statsWide = true;
	bool m_topArranged = false;
	int m_narrowMinWidth = 0;
	int m_tableMinWidth = 0;
	int m_wideTopHeight = 0;
	int m_narrowTopHeight = 0;
	int m_tableHeaderHeight = 0;
	int m_tableRowHeight = 0;
	int m_resetHeight = 0;

	// Baselines for the percentage rows (OBS pattern: 0xFFFFFFFF = take the
	// first reading as the baseline).
	uint32_t m_firstEncoded = 0xFFFFFFFF;
	uint32_t m_firstSkipped = 0xFFFFFFFF;

	// FPS of the vertical mix: the vertical canvas mix renders inside the same
	// graphics-thread loop (output_frames) as the main mix, so its cadence is
	// the global active FPS - mirror the horizontal stats and read obs_get_active_fps().

	// Output-row baseline + delta state (percentage re-baselining and the
	// bitrate-from-byte-delta computation, both OBS patterns).
	int m_firstOutputTotal = 0;
	int m_firstOutputDropped = 0;
	uint64_t m_lastBytesSent = 0;
	uint64_t m_lastBytesSentTime = 0;

	// Retained end-of-live display: an ended stream keeps its
	// final numbers under a grey Inactive until the next live session starts
	// (which clears and re-counts). Deliberately deviates from OBS Statistics,
	// which zeros the row when an output stops.
	bool m_hadLiveSession = false;
	bool m_showingRetained = false;
	PLSVerticalStreamSnapshot m_retainedSnapshot;
	long double m_retainedKbps = 0.0L;
};
