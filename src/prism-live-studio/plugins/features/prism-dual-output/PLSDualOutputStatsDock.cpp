/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSDualOutputStatsDock.h"

#include <algorithm>

#include <obs.h>
#include <obs.hpp>
#include <obs-module.h>
#include <util/platform.h>
#include <liblog.h>

#include <QGridLayout>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QLabel>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QShowEvent>
#include <QStackedLayout>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>

#include "PLSDualOutputManager.h"
#include "PLSDualOutputText.h"

#include <PluginCSS.h>

namespace {
constexpr const char *STATS_MODULE = "DualOutput.Stats";

constexpr int STATS_REFRESH_INTERVAL_MS = 2000; // OBS Statistics cadence (OBSBasicStats TIMER_INTERVAL)

// Warning/danger styling thresholds, verbatim from OBS Statistics.
constexpr long double STATS_WARNING_PERCENT = 1.0L;
constexpr long double STATS_DANGER_PERCENT = 5.0L;
constexpr long double STATS_FPS_WARNING_RATIO = 0.95L;
constexpr long double STATS_FPS_DANGER_RATIO = 0.8L;

// Figma defines a wide 828px dock and a narrow 670px dock. The outer dock owns
// the hard minimum; this content only selects its responsive layout from the
// outer-width design breakpoint.
constexpr int STATS_DOCK_DEFAULT_WIDTH = 828;
constexpr int STATS_CONTENT_MARGIN_PX = 16;
constexpr int STATS_SECTION_SPACING_PX = 8;
// QScrollArea's viewport/frame contributes about 1px around the child in the
// Prism dock theme. The 8px layout inset therefore gives Figma's 9px visual
// table padding from the dark surface to the header/content.
constexpr int STATS_TABLE_CONTENT_PADDING_PX = 8;
constexpr int STATS_TOP_SPACING_PX = 16;
// Deadband around the wide/narrow breakpoint so a dock parked exactly on it
// does not oscillate between the two arrangements.
constexpr int STATS_LAYOUT_HYSTERESIS_PX = 16;

// Theme status classes via the same mechanism as the frontend's setClasses():
// the "class" property selects .text-success/.text-warning/.text-danger from
// the theme - no hardcoded colors, and light/dark themes both work.
void setThemeClass(QWidget *widget, const QString &classes)
{
	if (widget->property("class").toString() == classes)
		return;
	widget->setProperty("class", classes);
	widget->style()->unpolish(widget);
	widget->style()->polish(widget);
}

// "%1 / %2 (%3%)" - the exact format OBS Statistics uses for frame counters.
QString makeFramesCounterText(uint32_t part, uint32_t total, long double percent)
{
	return QStringLiteral("%1 / %2 (%3%)").arg(QString::number(part), QString::number(total), QString::number(percent, 'f', 1));
}

QString makeTotalDataText(uint64_t totalBytes)
{
	long double num = (long double)totalBytes / (1024.0L * 1024.0L);
	const char *unit = "MiB";
	if (num > 1024) {
		num /= 1024;
		unit = "GiB";
	}
	return QStringLiteral("%1 %2").arg(num, 0, 'f', 1).arg(QLatin1String(unit));
}

QString makeBitrateText(long double kbps)
{
	long double num = kbps;
	const char *unit = "kb/s";
	if (num >= 10'000) {
		num /= 1000;
		unit = "Mb/s";
	}
	return QStringLiteral("%1 %2").arg(num, 0, 'f', 0).arg(QLatin1String(unit));
}

void stylePercentValue(QLabel *label, long double percent)
{
	if (percent > STATS_DANGER_PERCENT)
		setThemeClass(label, QStringLiteral("text-danger"));
	else if (percent > STATS_WARNING_PERCENT)
		setThemeClass(label, QStringLiteral("text-warning"));
	else
		setThemeClass(label, QString());
}
} // namespace

PLSDualOutputStatsDock::PLSDualOutputStatsDock(QWidget *parent) : QFrame(parent), m_timer(new QTimer(this)), m_statsSource(createDefaultVerticalStreamStatsSource())
{
	setObjectName(QStringLiteral("dualOutputStatsContent"));
	pls_use_css(this, QStringLiteral("PLSDualOutputStatsDock"));

	buildLayout();
	computeLayoutMetrics();
	setMinimumSize(minimumSizeHint());

	m_timer->setInterval(STATS_REFRESH_INTERVAL_MS);
	QObject::connect(m_timer, &QTimer::timeout, this, &PLSDualOutputStatsDock::updateStats);

	setDualOutputEnabled(false);
	PLS_INFO(STATS_MODULE, "vertical stats dock content created (live source: main-stream mirror until the vertical output interface lands)");
}

void PLSDualOutputStatsDock::buildLayout()
{
	m_contentStack = new QStackedLayout(this);
	m_contentStack->setContentsMargins(0, 0, 0, 0);

	m_statsPage = new QWidget(this);
	auto *mainLayout = new QVBoxLayout(m_statsPage);
	mainLayout->setContentsMargins(STATS_CONTENT_MARGIN_PX, STATS_CONTENT_MARGIN_PX, STATS_CONTENT_MARGIN_PX, STATS_CONTENT_MARGIN_PX);
	mainLayout->setSpacing(STATS_SECTION_SPACING_PX);

	/* ---- top performance stats, vertical-only values --------------------- */

	auto *topStatsWidget = new QWidget(m_statsPage);
	topStatsWidget->setObjectName(QStringLiteral("dualOutputStatsTopSection"));
	m_topStatsLayout = new QGridLayout(topStatsWidget);
	m_topStatsLayout->setContentsMargins(0, 0, 0, 0);
	m_topStatsLayout->setHorizontalSpacing(STATS_TOP_SPACING_PX);

	m_fpsValue = new QLabel(topStatsWidget);
	m_skippedFramesValue = new QLabel(topStatsWidget);
	m_fpsValue->setObjectName(QStringLiteral("dualOutputStatsFpsValue"));
	m_skippedFramesValue->setObjectName(QStringLiteral("dualOutputStatsSkippedFramesValue"));

	// Steady the encoding-lag counter so refreshing numbers never reflow the section.
	const QString framesSample = makeFramesCounterText(9999999, 9999999, 99.9L);
	const int framesWidth = m_skippedFramesValue->fontMetrics().horizontalAdvance(framesSample);
	m_skippedFramesValue->setMinimumWidth(framesWidth);

	m_statsEntries[0] = {new QLabel(QStringLiteral("FPS"), topStatsWidget), m_fpsValue};
	m_statsEntries[1] = {new QLabel(frontendText("Basic.Stats.SkippedFrames", "Skipped frames due to encoding lag"), topStatsWidget), m_skippedFramesValue};
	// OBSBasicStats leaves these type labels uncoloured, so they inherit the active
	// theme's normal text style. Keep that behaviour instead of overriding their
	// font, size, weight, or colour in the vertical dock.

	applyStatsLayoutMode(true);

	/* ---- the single output row (no Recording row) ---------- */

	auto *outputTableWidget = new QWidget(m_statsPage);
	outputTableWidget->setObjectName(QStringLiteral("dualOutputStatsOutputTable"));
	m_outputTableLayout = new QGridLayout(outputTableWidget);
	m_outputTableLayout->setContentsMargins(0, 0, 0, 0);

	int col = 0;
	auto addHeaderCol = [&](const char *localeKey, const char *fallback) {
		auto *label = new QLabel(frontendText(localeKey, fallback), outputTableWidget);
		m_outputTableLayout->addWidget(label, 0, col++);
	};
	addHeaderCol("Basic.Settings.Output", "Output");
	addHeaderCol("Basic.Stats.Status", "Status");
	addHeaderCol("Basic.Stats.DroppedFrames", "Dropped Frames (Network)");
	addHeaderCol("Basic.Stats.MegabytesSent", "Total Data Output");
	addHeaderCol("Basic.Stats.Bitrate", "Bitrate");

	m_outputNameValue = new QLabel(QString::fromUtf8(obs_module_text("DualOutput.StatsVerticalStream")), outputTableWidget);
	m_statusValue = new QLabel(outputTableWidget);
	m_droppedFramesValue = new QLabel(outputTableWidget);
	m_totalDataValue = new QLabel(outputTableWidget);
	m_bitrateValue = new QLabel(outputTableWidget);
	m_outputNameValue->setObjectName(QStringLiteral("dualOutputStatsOutputName"));
	m_statusValue->setObjectName(QStringLiteral("dualOutputStatsOutputStatus"));
	m_droppedFramesValue->setObjectName(QStringLiteral("dualOutputStatsOutputDropped"));
	m_totalDataValue->setObjectName(QStringLiteral("dualOutputStatsOutputData"));
	m_bitrateValue->setObjectName(QStringLiteral("dualOutputStatsOutputBitrate"));

	col = 0;
	m_outputTableLayout->addWidget(m_outputNameValue, 1, col++);
	m_outputTableLayout->addWidget(m_statusValue, 1, col++);
	m_outputTableLayout->addWidget(m_droppedFramesValue, 1, col++);
	m_outputTableLayout->addWidget(m_totalDataValue, 1, col++);
	m_outputTableLayout->addWidget(m_bitrateValue, 1, col++);

	m_droppedFramesValue->setMinimumWidth(framesWidth);

	auto *scrollContent = new QWidget();
	auto *scrollLayout = new QVBoxLayout(scrollContent);
	// The scroll area owns the table's dark surface. Keep its content inset from
	// that surface instead of relying on the outer dock margin, which only moves
	// the surface itself and leaves the header flush to its top-left corner.
	scrollLayout->setContentsMargins(STATS_TABLE_CONTENT_PADDING_PX, STATS_TABLE_CONTENT_PADDING_PX, STATS_TABLE_CONTENT_PADDING_PX, STATS_TABLE_CONTENT_PADDING_PX);
	scrollLayout->addWidget(outputTableWidget);
	scrollLayout->addStretch();

	m_scrollArea = new QScrollArea(m_statsPage);
	m_scrollArea->setObjectName(QStringLiteral("dualOutputStatsScrollArea"));
	m_scrollArea->setWidget(scrollContent);
	m_scrollArea->setWidgetResizable(true);

	/* ---- Reset ------------------------------------------------------------ */

	m_resetButton = new QPushButton(frontendText("Reset", "Reset"), m_statsPage);
	m_resetButton->setObjectName(QStringLiteral("dualOutputStatsResetButton"));
	QObject::connect(m_resetButton, &QPushButton::clicked, this, &PLSDualOutputStatsDock::resetStats);

	auto *buttonLayout = new QHBoxLayout();
	buttonLayout->addStretch();
	buttonLayout->addWidget(m_resetButton);

	mainLayout->addWidget(topStatsWidget);
	mainLayout->addWidget(m_scrollArea, 1);
	mainLayout->addLayout(buttonLayout);
	m_contentStack->addWidget(m_statsPage);

}

void PLSDualOutputStatsDock::setDualOutputEnabled(bool enabled)
{
	m_dualOutputEnabled = enabled;
	if (m_contentStack)
		m_contentStack->setCurrentWidget(m_statsPage);
	if (!enabled) {
		m_timer->stop();
		return;
	}
	if (isVisible()) {
		updateStats();
		m_timer->start(STATS_REFRESH_INTERVAL_MS);
	}
}

void PLSDualOutputStatsDock::applyStatsLayoutMode(bool wide)
{
	if (m_topArranged && m_statsWide == wide)
		return;
	m_topArranged = true;
	m_statsWide = wide;

	for (const StatsEntry &entry : m_statsEntries) {
		m_topStatsLayout->removeWidget(entry.name);
		m_topStatsLayout->removeWidget(entry.value);
	}
	for (int i = 0; i < 2; ++i) {
		// wide: FPS and encoding-lag stats share one row;
		// narrow: the two vertical-only stats stack into one column.
		const int row = wide ? i / 2 : i;
		const int col = wide ? (i % 2) * 2 : 0;
		m_topStatsLayout->addWidget(m_statsEntries[i].name, row, col);
		m_topStatsLayout->addWidget(m_statsEntries[i].value, row, col + 1);
	}
}

void PLSDualOutputStatsDock::computeLayoutMetrics()
{
	ensurePolished();

	applyStatsLayoutMode(true);
	m_topStatsLayout->activate();
	m_wideTopHeight = m_topStatsLayout->minimumSize().height();

	applyStatsLayoutMode(false);
	m_topStatsLayout->activate();
	m_narrowMinWidth = m_topStatsLayout->minimumSize().width() + 2 * STATS_CONTENT_MARGIN_PX;
	m_narrowTopHeight = m_topStatsLayout->minimumSize().height();

	applyStatsLayoutMode(true);

	m_outputTableLayout->activate();
	// +frame and a vertical scrollbar so the table itself never needs to scroll
	// horizontally at the minimum dock width (its floor is "contains the table").
	const int scrollChrome = m_scrollArea->frameWidth() * 2 + style()->pixelMetric(QStyle::PM_ScrollBarExtent);
	m_tableMinWidth = m_outputTableLayout->minimumSize().width() + scrollChrome + 2 * STATS_CONTENT_MARGIN_PX + 2 * STATS_TABLE_CONTENT_PADDING_PX;

	auto *header = qobject_cast<QLabel *>(m_outputTableLayout->itemAtPosition(0, 0)->widget());
	m_tableHeaderHeight = header->sizeHint().height();
	m_tableRowHeight = m_statusValue->sizeHint().height();
	m_resetHeight = m_resetButton->sizeHint().height();

	// The table area keeps at least header + one row visible; the rest scrolls
	// inside the table region (the Figma minimum-height state).
	m_scrollArea->setMinimumHeight(m_tableHeaderHeight + m_tableRowHeight + m_outputTableLayout->verticalSpacing() + m_scrollArea->frameWidth() * 2 +
						     2 * STATS_TABLE_CONTENT_PADDING_PX);
}

QSize PLSDualOutputStatsDock::minimumSizeHint() const
{
	const int minWidth = std::max(m_tableMinWidth, m_narrowMinWidth);
	const int minHeight = m_narrowTopHeight + m_tableHeaderHeight + m_tableRowHeight + m_resetHeight + 2 * STATS_CONTENT_MARGIN_PX +
				      2 * STATS_SECTION_SPACING_PX + 2 * STATS_TABLE_CONTENT_PADDING_PX;
	return QSize(minWidth, minHeight);
}

QSize PLSDualOutputStatsDock::sizeHint() const
{
	const QSize minSize = minimumSizeHint();
	// Height is not specified by the design ("height not defined") - three table rows of
	// breathing space plus the fixed sections reads well at any font scale.
	const int height = m_wideTopHeight + m_tableHeaderHeight + 3 * m_tableRowHeight + m_resetHeight + 2 * STATS_CONTENT_MARGIN_PX +
			       2 * STATS_SECTION_SPACING_PX + 2 * STATS_TABLE_CONTENT_PADDING_PX;
	return QSize(std::max(STATS_DOCK_DEFAULT_WIDTH, minSize.width()), std::max(height, minSize.height()));
}

void PLSDualOutputStatsDock::resizeEvent(QResizeEvent *event)
{
	QFrame::resizeEvent(event);
	const int width = event->size().width();
	const bool wide = m_statsWide ? width >= STATS_DOCK_DEFAULT_WIDTH - STATS_LAYOUT_HYSTERESIS_PX : width >= STATS_DOCK_DEFAULT_WIDTH + STATS_LAYOUT_HYSTERESIS_PX;
	if (wide != m_statsWide)
		applyStatsLayoutMode(wide);
}

void PLSDualOutputStatsDock::showEvent(QShowEvent *event)
{
	QFrame::showEvent(event);
	if (m_dualOutputEnabled) {
		updateStats();
		m_timer->start(STATS_REFRESH_INTERVAL_MS);
	}
}

void PLSDualOutputStatsDock::hideEvent(QHideEvent *event)
{
	QFrame::hideEvent(event);
	m_timer->stop();
}

void PLSDualOutputStatsDock::resetStats()
{
	m_firstEncoded = 0xFFFFFFFF;
	m_firstSkipped = 0xFFFFFFFF;

	PLSVerticalStreamSnapshot snapshot;
	if (m_statsSource)
		m_statsSource->query(snapshot);
	m_firstOutputTotal = snapshot.totalFrames;
	m_firstOutputDropped = snapshot.droppedFrames;
	m_lastBytesSent = 0;
	m_lastBytesSentTime = 0;
	// Reset also drops the retained end-of-live numbers; an inactive row goes
	// back to zeros (a live one is simply re-baselined and keeps updating).
	m_hadLiveSession = false;
	m_showingRetained = false;

	if (m_dualOutputEnabled) {
		m_timer->start(STATS_REFRESH_INTERVAL_MS);
		updateStats();
	}
	PLS_INFO(STATS_MODULE, "vertical stats reset by the user");
}

void PLSDualOutputStatsDock::updateStats()
{
	if (!m_dualOutputEnabled)
		return;
	updateTopStats();
	updateOutputRow();
}

void PLSDualOutputStatsDock::updateTopStats()
{
	PLSDualOutputManager *manager = PLSDualOutputManager::instance();

	// Re-fetched every tick, never cached: the vertical mix is destroyed and
	// rebuilt on every main video reset, so a held video_t would dangle.
	video_t *video = manager->interfaceVideo(); // borrowed, owned by the canvas mix

	double targetFps = 0.0;
	obs_video_info ovi;
	if (manager->interfaceVideoInfo(ovi) && ovi.fps_num)
		targetFps = (double)ovi.fps_num / (double)ovi.fps_den;
	if (targetFps <= 0.0 && video)
		targetFps = video_output_get_frame_rate(video);

	/* FPS of the vertical mix. The vertical canvas mix is rendered in the same
	 * output_frames() pass as the main mix, so its cadence equals the global
	 * active FPS - the same source the horizontal statistics use. Previously
	 * this was derived from video_output_get_total_frames(), which only advances
	 * under a raw CPU consumer and therefore stalled at 0 with GPU texture
	 * encoders (NVENC). */
	if (video) {
		const double curFps = obs_get_active_fps();
		m_fpsValue->setText(QString::number(curFps, 'f', 2));
		if (targetFps > 0.0) {
			if (curFps < targetFps * STATS_FPS_DANGER_RATIO)
				setThemeClass(m_fpsValue, QStringLiteral("text-danger"));
			else if (curFps < targetFps * STATS_FPS_WARNING_RATIO)
				setThemeClass(m_fpsValue, QStringLiteral("text-warning"));
			else
				setThemeClass(m_fpsValue, QString());
		}
	}
	// Interface down (mid collection-switch etc.): the last reading stays - the
	// dock can still be visible while the mix is rebuilt.

	/* Skipped frames due to encoding lag: REAL per-mix counters off the
	 * vertical canvas video. */
	if (video) {
		uint32_t totalEncoded = video_output_get_total_frames(video);
		uint32_t totalSkipped = video_output_get_skipped_frames(video);
		if (totalEncoded < m_firstEncoded || totalSkipped < m_firstSkipped) {
			m_firstEncoded = totalEncoded;
			m_firstSkipped = totalSkipped;
		}
		totalEncoded -= m_firstEncoded;
		totalSkipped -= m_firstSkipped;
		const long double percent = totalEncoded ? (long double)totalSkipped / (long double)totalEncoded * 100.0L : 0.0L;
		m_skippedFramesValue->setText(makeFramesCounterText(totalSkipped, totalEncoded, percent));
		stylePercentValue(m_skippedFramesValue, percent);
	}
}

void PLSDualOutputStatsDock::updateOutputRow()
{
	PLSVerticalStreamSnapshot snapshot;
	if (m_statsSource)
		m_statsSource->query(snapshot);
	const uint64_t now = os_gettime_ns();

	if (snapshot.active) {
		if (m_showingRetained) {
			// A new live session: the retained end-of-live display clears and the
			// row re-counts from scratch.
			m_showingRetained = false;
			m_firstOutputTotal = snapshot.totalFrames;
			m_firstOutputDropped = snapshot.droppedFrames;
			m_lastBytesSent = 0;
			m_lastBytesSentTime = 0;
			PLS_INFO(STATS_MODULE, "vertical stream live again - retained session stats cleared, counting fresh");
		}
		m_hadLiveSession = true;
		displayLiveSnapshot(snapshot, now);
		return;
	}

	if (m_hadLiveSession && !m_showingRetained) {
		m_showingRetained = true;
		PLS_INFO(STATS_MODULE, "vertical stream ended - retaining the final session stats (data %llu bytes)", (unsigned long long)m_retainedSnapshot.totalBytes);
	}

	if (m_showingRetained) {
		setThemeClass(m_statusValue, QString());
		m_statusValue->setText(frontendText("Basic.Stats.Status.Inactive", "Inactive"));
		const int total = m_retainedSnapshot.totalFrames - m_firstOutputTotal;
		const int dropped = m_retainedSnapshot.droppedFrames - m_firstOutputDropped;
		const long double percent = total > 0 ? (long double)dropped / (long double)total * 100.0L : 0.0L;
		m_droppedFramesValue->setText(makeFramesCounterText((uint32_t)std::max(0, dropped), (uint32_t)std::max(0, total), percent));
		stylePercentValue(m_droppedFramesValue, percent);
		m_totalDataValue->setText(makeTotalDataText(m_retainedSnapshot.totalBytes));
		m_bitrateValue->setText(makeBitrateText(m_retainedKbps));
	} else {
		displayPreLiveZeros();
	}
}

void PLSDualOutputStatsDock::displayLiveSnapshot(const PLSVerticalStreamSnapshot &snapshot, uint64_t now)
{
	if (snapshot.reconnecting) {
		m_statusValue->setText(frontendText("Basic.Stats.Status.Reconnecting", "Reconnecting"));
		setThemeClass(m_statusValue, QStringLiteral("text-danger"));
	} else {
		m_statusValue->setText(frontendText("Basic.Stats.Status.Live", "LIVE"));
		setThemeClass(m_statusValue, QStringLiteral("text-success"));
	}

	if (snapshot.totalFrames < m_firstOutputTotal || snapshot.droppedFrames < m_firstOutputDropped) {
		m_firstOutputTotal = 0;
		m_firstOutputDropped = 0;
	}
	const int total = snapshot.totalFrames - m_firstOutputTotal;
	const int dropped = snapshot.droppedFrames - m_firstOutputDropped;
	const long double percent = total ? (long double)dropped / (long double)total * 100.0L : 0.0L;
	m_droppedFramesValue->setText(makeFramesCounterText((uint32_t)dropped, (uint32_t)total, percent));
	stylePercentValue(m_droppedFramesValue, percent);

	m_totalDataValue->setText(makeTotalDataText(snapshot.totalBytes));

	// Bitrate from the bytes delta between ticks (OBS formula): a restarted
	// output reports fewer bytes again, which re-zeros the delta state.
	uint64_t bytesSent = snapshot.totalBytes;
	if (bytesSent < m_lastBytesSent)
		bytesSent = 0;
	if (bytesSent == 0)
		m_lastBytesSent = 0;

	long double kbps = 0.0L;
	if (m_lastBytesSentTime) {
		const uint64_t bitsBetween = (bytesSent - m_lastBytesSent) * 8;
		const long double timePassed = (long double)(now - m_lastBytesSentTime) / 1000000000.0L;
		kbps = timePassed > 0.01L ? (long double)bitsBetween / timePassed / 1000.0L : 0.0L;
	}
	m_lastBytesSent = bytesSent;
	m_lastBytesSentTime = now;
	m_bitrateValue->setText(makeBitrateText(kbps));

	// Every live tick refreshes the retained snapshot: an ended stream shows
	// exactly these final numbers until the next session starts.
	m_retainedSnapshot = snapshot;
	m_retainedKbps = kbps;
}

void PLSDualOutputStatsDock::displayPreLiveZeros()
{
	setThemeClass(m_statusValue, QString());
	m_statusValue->setText(frontendText("Basic.Stats.Status.Inactive", "Inactive"));
	m_droppedFramesValue->setText(makeFramesCounterText(0, 0, 0.0L));
	stylePercentValue(m_droppedFramesValue, 0.0L);
	m_totalDataValue->setText(makeTotalDataText(0));
	m_bitrateValue->setText(makeBitrateText(0.0L));
}
