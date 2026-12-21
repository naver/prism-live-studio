/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "bkg-picker.hpp"

#include "bkg-cell.hpp"
#include "hover-icon-button.hpp"
#include "sp-checkbox.hpp"
#include "sp-pill-tab-button.hpp"
#include "sp-scrollbar.hpp"

#include "../bkg-compat.hpp"
#include "../bkg-resource-rules.hpp"
#include "../media-info.h"

#include <PLSTextLoadingView.h>
#include <libprism.h>
#include <obs-module.h>
#include <obs.hpp>

#include <algorithm>
#include <functional>
#include <list>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include <QButtonGroup>
#include <QAbstractButton>
#include <QApplication>
#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QDialogButtonBox>
#include <QEnterEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QLayoutItem>
#include <QPair>
#include <QPointer>
#include <QPushButton>
#include <QRunnable>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSizePolicy>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSize>
#include <QStackedWidget>
#include <QStyle>
#include <QStringList>
#include <QTimer>
#include <QToolButton>
#include <QThread>
#include <QThreadPool>
#include <QUuid>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QMouseEvent>

namespace {
constexpr int kGridColumns = 4;
constexpr int kCellWidth = 157;
constexpr int kCellHeight = 88;
// Rounding slack for reserveTextWidth(): the resolved-font advance is exact, this only
// absorbs the sub-pixel rounding a style may add around the text rect.
constexpr int kTextWidthSlack = 4;
constexpr int kThumbW = 600;
constexpr int kThumbH = 337;

// The MY-grid "+" cell. A QToolButton, not a QPushButton: the host OBS theme pins every
// QPushButton to its own height, padding and margin (Yami.obt QPushButton) and Components.css
// pins them to 38px, which distorts a setFixedSize(157, 88) cell; QToolButton carries no such
// height constraint. SPImageCell (libsource-property) is a QToolButton for the same reason.
// Swapping default/over/click icons here mirrors the original PLSMotionAddButton::eventFilter,
// so the "+" lights up on hover and press.
class AddCellButton : public QToolButton {
public:
	AddCellButton(const QString &normalPath, const QString &hoverPath, const QString &pressedPath, const QSize &iconSz, QWidget *parent)
		: QToolButton(parent), m_normalIcon(normalPath), m_hoverIcon(hoverPath), m_pressedIcon(pressedPath)
	{
		setIconSize(iconSz);
		setIcon(m_normalIcon);
		// Track the pressed state through pressed/released rather than the mouse handlers, so the
		// icon follows every way QAbstractButton can arm the button: a mouse press, a keyboard
		// activation on a focused button (which never reaches mouse*Event, yet does light up the
		// QSS :pressed background), and dragging off a pressed button and back (mouseMoveEvent
		// flips isDown() and emits these signals too). Hover has no such signal, hence the two
		// event overrides below.
		connect(this, &QAbstractButton::pressed, this, &AddCellButton::updateIcon);
		connect(this, &QAbstractButton::released, this, &AddCellButton::updateIcon);
	}

protected:
	void enterEvent(QEnterEvent *e) override
	{
		QToolButton::enterEvent(e);
		updateIcon();
	}
	void leaveEvent(QEvent *e) override
	{
		QToolButton::leaveEvent(e);
		updateIcon();
	}

private:
	// Derived from the resulting state instead of hardcoded per event, so no transition can leave
	// the icon disagreeing with the background the QSS state rules paint.
	void updateIcon() { setIcon(isDown() ? m_pressedIcon : (underMouse() ? m_hoverIcon : m_normalIcon)); }

	QIcon m_normalIcon;
	QIcon m_hoverIcon;
	QIcon m_pressedIcon;
};

// A QSS-resolved font only takes effect at polish time, but a bare QCheckBox and a
// padding:0 flat QPushButton both size themselves from the metrics they have before
// that, which under-measures the longer translations and clips their tail (see
// the Japanese "Motion Off" label). Reserve the advance the resolved
// font actually needs plus the control's own non-text width, as a minimum only, so a
// language wider than any tested one can still grow instead of being clipped.
void reserveTextWidth(QWidget *widget, const QString &text, int extraWidth)
{
	widget->ensurePolished();
	const int advance = QFontMetrics(widget->font()).horizontalAdvance(text);
	widget->setMinimumWidth(advance + extraWidth);
}

// Stable automation locator for a tab button. The local tabs keep the names they always had;
// a server tab derives one from its groupId, sanitized to [A-Za-z0-9_] so an unexpected server
// id cannot produce an object name that breaks a QSS selector or a test locator.
QString tabObjectName(bkg::tab_kind_t kind, const QString &groupId)
{
	if (kind == bkg::tab_kind_t::Recent) {
		return QStringLiteral("bkgTabRecent");
	}
	if (kind == bkg::tab_kind_t::My) {
		return QStringLiteral("bkgTabMy");
	}

	QString sanitized;
	sanitized.reserve(groupId.size());
	for (const QChar c : groupId) {
		sanitized.append((c.isLetterOrNumber() && c.unicode() < 128) ? c : QLatin1Char('_'));
	}
	return QStringLiteral("bkgTab_") + sanitized;
}

QString moduleText(const char *key)
{
	QString text = QString::fromUtf8(obs_module_text(key));
	text.replace(QStringLiteral("\\n"), QStringLiteral("\n"));
	return text;
}

// Tracks background-import threads (see importFiles()) so obs_module_unload() can join
// them before the plugin DLL is unmapped; those threads run this DLL's own decode code
// (decodeImportBatch/media-info) and must not be left detached to outlive it.
class ImportThreadTracker {
public:
	void add(std::thread &&t)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_threads.push_back(std::move(t));
	}

	void joinAll()
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (auto &t : m_threads) {
			if (t.joinable()) {
				t.join();
			}
		}
		m_threads.clear();
	}

private:
	std::mutex m_mutex;
	std::vector<std::thread> m_threads;
};

ImportThreadTracker &importThreadTracker()
{
	static ImportThreadTracker tracker;
	return tracker;
}

QThreadPool &thumbnailThreadPool()
{
	static QThreadPool pool;
	static const bool configured = [] {
		pool.setMaxThreadCount(std::max(1, std::min(4, QThread::idealThreadCount())));
		return true;
	}();
	Q_UNUSED(configured);
	return pool;
}

class FunctionRunnable final : public QRunnable {
public:
	explicit FunctionRunnable(std::function<void()> function) : m_function(std::move(function)) {}

	void run() override { m_function(); }

private:
	std::function<void()> m_function;
};

// Alert button labels come from this plugin's own 7-language locale (not the OBS
// frontend's ~75-language set), matching the plugin's supported-language policy.
bool confirmAlert(QWidget *parent, const QString &message)
{
	return pls_alert_view(parent, moduleText("VirtualBackground.Alert.Title"), message,
			      {{QDialogButtonBox::Yes, moduleText("VirtualBackground.Yes")}, {QDialogButtonBox::No, moduleText("VirtualBackground.No")}},
			      QDialogButtonBox::No) == QDialogButtonBox::Yes;
}

bool showResourceDownloadFailedAlert(QWidget *parent)
{
	return pls_alert_view(parent, moduleText("VirtualBackground.Alert.Title"), moduleText("VirtualBackground.ResourceDownloadFailed"),
			      {{QDialogButtonBox::Retry, moduleText("VirtualBackground.Retry")}, {QDialogButtonBox::Ok, moduleText("VirtualBackground.OK")}},
			      QDialogButtonBox::Retry) == QDialogButtonBox::Retry;
}

const QSet<QString> &imageExts()
{
	static const QSet<QString> s = {QStringLiteral("bmp"),  QStringLiteral("tga"), QStringLiteral("png"), QStringLiteral("jpg"),
					QStringLiteral("jpeg"), QStringLiteral("psd"), QStringLiteral("jfif")};
	return s;
}
const QSet<QString> &videoExts()
{
	static const QSet<QString> s = {QStringLiteral("mp4"), QStringLiteral("ts"),  QStringLiteral("mov"),  QStringLiteral("flv"),
					QStringLiteral("mkv"), QStringLiteral("avi"), QStringLiteral("webm"), QStringLiteral("gif")};
	return s;
}

bool exceedsResolutionLimit(const QSize &size)
{
	return static_cast<qint64>(size.width()) * size.height() >= 3840LL * 2160;
}

// Save a decoded RGBA QImage as the item thumbnail, cover-scaled to at least kThumbW x kThumbH
// (narrower-than-target images scale to width, wider-than-target images scale to height; the
// original saveImages() this replicates used scaledToWidth(kThumbH) for the wide branch, which
// scales the WIDTH to the HEIGHT constant and undersizes the result well below the target box).
bool saveThumbnail(const QImage &frame, const QString &thumbPath)
{
	const double imageWHA = static_cast<double>(frame.width()) / static_cast<double>(frame.height());
	const double thumbnailWHA = static_cast<double>(kThumbW) / static_cast<double>(kThumbH);
	const QImage thumbnail = (imageWHA < thumbnailWHA) ? frame.scaledToWidth(kThumbW) : frame.scaledToHeight(kThumbH);
	return thumbnail.save(thumbPath, "PNG");
}

enum class ImportStatus { Ok, DecodeFailed, Exceeds };

// Probe one file with media-info (the trimmed FFmpeg decoder ported from the
// original virtual-template), replicating its process(): decode the first frame,
// derive motion/static from the frame count, enforce the 4K area limit, and write
// the thumbnail. type: 1 = motion, 2 = static.
ImportStatus importProbe(const QString &file, const QString &thumbPath, const QString &staticFramePath, QSize *outSize, int *outType)
{
	const QString ext = QFileInfo(file).suffix().toLower();

	media_info_t mi;
	if (!mi_open(&mi, file.toUtf8().constData(), MI_OPEN_DIRECTLY)) {
		return ImportStatus::DecodeFailed;
	}

	int type = videoExts().contains(ext) ? 1 : 2;
	const long long frameCount = mi_get_int(&mi, "frame_count");
	if (ext == QStringLiteral("gif")) {
		if (frameCount <= 3) {
			type = 2; // a near-static GIF counts as an image
		}
	} else if (type == 2 && frameCount > 3) {
		type = 1; // a still-image suffix that is actually animated
	}

	const int w = static_cast<int>(mi_get_int(&mi, "width"));
	const int h = static_cast<int>(mi_get_int(&mi, "height"));
	if (w <= 0 || h <= 0) {
		mi_free(&mi);
		return ImportStatus::DecodeFailed;
	}
	if (exceedsResolutionLimit(QSize(w, h))) {
		mi_free(&mi);
		return ImportStatus::Exceeds;
	}

	auto *frame = static_cast<mi_frame_t *>(mi_get_obj(&mi, "first_frame_obj"));
	if (!frame || !frame->data) {
		mi_free(&mi);
		return ImportStatus::DecodeFailed;
	}

	// first_frame is AV_PIX_FMT_RGBA; wrap as RGBX8888 exactly like the original.
	const QImage img(reinterpret_cast<const uchar *>(frame->data), w, h, QImage::Format_RGBX8888);
	const bool saved = saveThumbnail(img, thumbPath);
	const QImage fullResImg(reinterpret_cast<const uchar *>(frame->data), w, h, QImage::Format_RGBA8888);
	const bool savedStaticFrame = ext != QStringLiteral("gif") || fullResImg.save(staticFramePath, "PNG");
	mi_free(&mi); // frees frame->data; saveThumbnail already produced an independent scaled copy

	if (!saved || !savedStaticFrame) {
		return ImportStatus::DecodeFailed;
	}
	*outSize = QSize(w, h);
	*outType = type;
	return ImportStatus::Ok;
}

// One decoded import candidate; produced on the worker thread, applied on the UI thread.
struct ImportResult {
	ImportStatus status = ImportStatus::DecodeFailed;
	QString itemId;
	QString file;
	QString thumbPath;
	QString staticFramePath;
	int type = 2;
};

// Worker-thread batch decode: media-info is pure FFmpeg (no OBS source / graphics / Qt
// UI), so decoding + thumbnail writes are safe off the UI thread. Returns per-file
// results for the UI thread to register and display.
QList<ImportResult> decodeImportBatch(const QStringList &files, const QString &base)
{
	QList<ImportResult> results;
	for (const QString &file : files) {
		const QFileInfo fi(file);
		if (!fi.isFile()) {
			continue;
		}
		const QString ext = fi.suffix().toLower();
		if (!imageExts().contains(ext) && !videoExts().contains(ext)) {
			continue;
		}
		ImportResult r;
		r.itemId = QUuid::createUuid().toString(QUuid::Id128);
		r.file = file;
		r.thumbPath = base + r.itemId + QStringLiteral("_thunmb.png");
		if (ext == QStringLiteral("gif")) {
			r.staticFramePath = base + r.itemId + QStringLiteral("_static.png");
		}
		QSize size;
		r.status = importProbe(file, r.thumbPath, r.staticFramePath, &size, &r.type);
		results.append(r);
	}
	return results;
}

// Live background-template sources whose selected item_id matches. Collect refs
// during enumeration and act afterwards (obs_enum_sources holds an internal lock).
std::list<OBSSourceAutoRelease> sourcesUsingItem(const QString &itemId)
{
	struct Ctx {
		QByteArray id;
		std::list<OBSSourceAutoRelease> found;
	} ctx;
	ctx.id = itemId.toUtf8();

	obs_enum_sources(
		[](void *param, obs_source_t *source) -> bool {
			auto *c = static_cast<Ctx *>(param);
			if (qstrcmp(obs_source_get_id(source), "prism_background_template_source") != 0) {
				return true;
			}
			OBSDataAutoRelease s = obs_source_get_settings(source);
			if (c->id == obs_data_get_string(s, "item_id")) {
				c->found.emplace_back(obs_source_get_ref(source));
			}
			return true;
		},
		&ctx);
	return std::move(ctx.found);
}

// Reset a source back to "no background", matching what onRestoreDefaults applies.
void clearSourceBackground(obs_source_t *source)
{
	OBSDataAutoRelease s = obs_source_get_settings(source);
	obs_data_set_string(s, "item_id", "");
	obs_data_set_int(s, "item_type", 0);
	obs_data_set_bool(s, "motion_enabled", false);
	obs_data_set_string(s, "file_path", "");
	obs_data_set_string(s, "image_file_path", "");
	obs_data_set_string(s, "thumbnail_file_path", "");
	obs_source_update(source, s);
}

// Path comparison follows the platform filesystem: a case-insensitive compare on Linux would let a
// sibling "VIRTUAL_BG/..." pass as if it were ours.
constexpr Qt::CaseSensitivity kPathCaseSensitivity =
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
	Qt::CaseInsensitive;
#else
	Qt::CaseSensitive;
#endif

// Whether canonical dir is base itself or below it, compared component by component: a plain string
// prefix also accepts ".../virtual_bg_backup" as being inside ".../virtual_bg".
bool isSameOrInsideDir(const QString &base, const QString &dir)
{
	const QStringList baseParts = QDir::cleanPath(base).split(QLatin1Char('/'), Qt::SkipEmptyParts);
	const QStringList dirParts = QDir::cleanPath(dir).split(QLatin1Char('/'), Qt::SkipEmptyParts);
	if (baseParts.isEmpty() || dirParts.size() < baseParts.size()) {
		return false;
	}
	for (qsizetype i = 0; i < baseParts.size(); ++i) {
		if (dirParts[i].compare(baseParts[i], kPathCaseSensitivity) != 0) {
			return false;
		}
	}
	return true;
}

// Whether a thumbnail path lives in the appdata dir this plugin owns. Every write to or
// removal of a thumbnail is gated on this, so a hand-edited customItems.json attr can never
// make us touch a file elsewhere. Both sides are canonicalized first, so neither ".." nor a
// symlink planted inside virtual_bg can redirect a write out of the dir; canonicalization of a
// missing dir yields an empty string, which fails closed.
bool isOwnThumbnailPath(const QString &thumbnailPath)
{
	if (thumbnailPath.isEmpty()) {
		return false;
	}

	const QString base = QDir(pls::rsm::getAppDataPath(QStringLiteral("virtual_bg/"))).canonicalPath();
	if (base.isEmpty()) {
		return false;
	}

	const QFileInfo fi(thumbnailPath);
	// A symlinked target would pass a containment check while writing/removing elsewhere.
	if (fi.isSymLink()) {
		return false;
	}
	// The file itself may legitimately not exist yet (thumbnail repair writes it), so canonicalize
	// its parent dir and leave the file name as a plain component.
	const QString parentDir = QFileInfo(fi.absolutePath()).canonicalFilePath();
	if (parentDir.isEmpty() || fi.fileName().isEmpty()) {
		return false;
	}
	return isSameOrInsideDir(base, parentDir);
}

// Remove an imported item's cached thumbnail, but only within our appdata dir.
void removeThumbnailFile(const QString &thumbnailPath)
{
	const QFileInfo fi(thumbnailPath);
	if (fi.isFile() && isOwnThumbnailPath(thumbnailPath)) {
		QFile::remove(fi.absoluteFilePath());
	}
	const QString suffix = QStringLiteral("_thunmb.png");
	if (fi.fileName().endsWith(suffix) && isOwnThumbnailPath(thumbnailPath)) {
		const QString staticFramePath = fi.absolutePath() + QLatin1Char('/') + fi.fileName().left(fi.fileName().size() - suffix.size()) + QStringLiteral("_static.png");
		const QFileInfo staticFrameInfo(staticFramePath);
		if (staticFrameInfo.isFile() && !staticFrameInfo.isSymLink()) {
			QFile::remove(staticFrameInfo.absoluteFilePath());
		}
	}
}

} // namespace

void BackgroundTemplatePicker::loadThumbnailAsync(const QString &itemId, const QString &thumbnailPath)
{
	QPointer<BackgroundTemplatePicker> pickerGuard(this);
	const qreal devicePixelRatio = devicePixelRatioF();
	const QSize maxThumbnailSize(qRound(kCellWidth * devicePixelRatio), qRound(kCellHeight * devicePixelRatio));
	const auto generationCounter = m_thumbnailLoadGeneration;
	const quint64 generation = generationCounter->load(std::memory_order_relaxed);
	thumbnailThreadPool().start(new FunctionRunnable([pickerGuard, itemId, thumbnailPath, maxThumbnailSize, devicePixelRatio, generationCounter, generation]() {
		if (generationCounter->load(std::memory_order_relaxed) != generation) {
			return;
		}
		QImage thumbnail(thumbnailPath);
		if (generationCounter->load(std::memory_order_relaxed) != generation) {
			return;
		}
		if (thumbnail.isNull()) {
			pls_async_call_mt(pickerGuard, [itemId, generationCounter, generation](BackgroundTemplatePicker *picker) {
				if (generationCounter->load(std::memory_order_relaxed) == generation) {
					picker->m_pendingThumbnailCells.remove(itemId);
				}
			});
			return;
		}
		const QImage scaled = thumbnail.scaled(maxThumbnailSize, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
		if (generationCounter->load(std::memory_order_relaxed) != generation) {
			return;
		}
		QRect crop(QPoint(0, 0), maxThumbnailSize);
		crop.moveCenter(scaled.rect().center());
		thumbnail = scaled.copy(crop);
		pls_async_call_mt(pickerGuard, [itemId, thumbnailPath, thumbnail, devicePixelRatio, generationCounter, generation](BackgroundTemplatePicker *picker) {
			if (generationCounter->load(std::memory_order_relaxed) != generation) {
				return;
			}
			auto pending = picker->m_pendingThumbnailCells.find(itemId);
			QList<QPointer<BackgroundTemplateCell>> cells;
			if (pending != picker->m_pendingThumbnailCells.end()) {
				cells = pending.value();
				picker->m_pendingThumbnailCells.erase(pending);
			}
			const bool hasCell = std::any_of(cells.cbegin(), cells.cend(), [](const auto &cell) { return !cell.isNull(); });
			if (!hasCell) {
				const auto item = BKG_TEMPLATE_CATEGORY->findById(itemId);
				if (item.itemId == itemId && item.thumbnailPath == thumbnailPath) {
					BKG_TEMPLATE_CATEGORY->cacheThumbnail(itemId, thumbnail, devicePixelRatio);
				}
				return;
			}
			BKG_TEMPLATE_CATEGORY->cacheThumbnail(itemId, thumbnail, devicePixelRatio);
			for (const auto &cell : std::as_const(cells)) {
				if (cell) {
					cell->setThumbnailImage(thumbnail);
			}
			}
		});
	}));
}

BackgroundTemplatePicker::BackgroundTemplatePicker(QWidget *parent) : QWidget(parent)
{
	buildUi();
}

void BackgroundTemplatePicker::buildUi()
{
	setObjectName(QStringLiteral("bkgTemplatePicker"));
	auto *root = new QVBoxLayout(this);
	root->setContentsMargins(20, 0, 9, 15);
	root->setSpacing(14);

	QHBoxLayout *topRow = new QHBoxLayout();
	// Match the tab row's leading edge with the thumbnail grid below. The picker itself
	// already supplies the 20px left inset.
	topRow->setContentsMargins(0, 0, 10, 0);
	topRow->setSpacing(8);

	m_tabGroup = new QButtonGroup(this);
	m_tabGroup->setExclusive(true);

	m_tabLeftArrow = new QToolButton(this);
	m_tabLeftArrow->setObjectName(QStringLiteral("bkgTabLeftArrow"));
	m_tabLeftArrow->setFixedSize(32, 37);
	m_tabLeftArrow->setAutoRaise(true);
	m_tabLeftArrow->setCursor(Qt::PointingHandCursor);
	m_tabLeftArrow->setToolTip(tr("Scroll tabs left"));
	m_tabLeftArrow->hide();

	m_tabScrollArea = new QScrollArea(this);
	m_tabScrollArea->setObjectName(QStringLiteral("bkgTabScrollArea"));
	m_tabScrollArea->setFrameShape(QFrame::NoFrame);
	m_tabScrollArea->setWidgetResizable(false);
	m_tabScrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_tabScrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_tabScrollArea->setMinimumWidth(0);
	m_tabScrollArea->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
	// Leave enough vertical room for the 35px pill and the style/viewport's edge pixels.
	m_tabScrollArea->setFixedHeight(43);
	m_tabScrollArea->viewport()->installEventFilter(this);

	m_tabScrollContent = new QWidget(m_tabScrollArea);
	m_tabScrollContent->setObjectName(QStringLiteral("bkgTabScrollContent"));
	m_tabScrollContent->setFixedHeight(43);
	m_tabScrollContent->installEventFilter(this);
	m_tabLayout = new QHBoxLayout(m_tabScrollContent);
	m_tabLayout->setContentsMargins(0, 0, 0, 0);
	m_tabLayout->setSpacing(8);
	m_tabLayout->setAlignment(Qt::AlignVCenter);
	m_tabLayout->setSizeConstraint(QLayout::SetMinimumSize);
	m_tabScrollArea->setWidget(m_tabScrollContent);

	m_tabRightArrow = new QToolButton(this);
	m_tabRightArrow->setObjectName(QStringLiteral("bkgTabRightArrow"));
	m_tabRightArrow->setFixedSize(32, 37);
	m_tabRightArrow->setAutoRaise(true);
	m_tabRightArrow->setCursor(Qt::PointingHandCursor);
	m_tabRightArrow->setToolTip(tr("Scroll tabs right"));
	m_tabRightArrow->hide();

	connect(m_tabLeftArrow, &QToolButton::clicked, this, [this]() { scrollTabs(-1); });
	connect(m_tabRightArrow, &QToolButton::clicked, this, [this]() { scrollTabs(1); });
	connect(m_tabScrollArea->horizontalScrollBar(), &QScrollBar::valueChanged, this, [this]() { updateTabScrollButtons(); });
	connect(m_tabScrollArea->horizontalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int) {
		updateTabScrollButtons();
	});

	m_motionOff = new SPCheckBox(QString::fromUtf8(obs_module_text("VirtualBackground.MotionOff")), this);
	m_motionOff->setObjectName(QStringLiteral("bkgMotionOff"));
	m_motionOff->setFixedHeight(35);
	m_motionOff->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
	m_motionOff->setEnabled(false);

	topRow->addWidget(m_tabLeftArrow, 0, Qt::AlignVCenter);
	topRow->addWidget(m_tabScrollArea, 1);
	topRow->addWidget(m_tabRightArrow, 0, Qt::AlignVCenter);
	topRow->addWidget(m_motionOff, 0, Qt::AlignVCenter | Qt::AlignRight);
	root->addLayout(topRow);

	m_stack = new QStackedWidget(this);
	m_stack->setObjectName(QStringLiteral("bkgTabStack"));
	root->addWidget(m_stack, 1);

	connect(m_tabGroup, &QButtonGroup::idClicked, this, [this](int tab) {
		if (tab < 0 || tab >= m_tabs.size()) {
			return;
		}
		m_homeTabSelectionPending = false;
		cancelPendingSelection();
		// Build a tab only on first access. Rebuilding on every switch retries failed thumbnail
		// requests because the completion callback removes their in-flight markers. Successful
		// downloads still update the existing cells through onItemDownloaded().
		if (!m_tabs[tab].built) {
			rebuildPage(tab);
		}
		applyHighlight();
		m_stack->setCurrentIndex(tab);
		ensureTabButtonVisible(tab);
	});
	connect(m_motionOff, &QCheckBox::clicked, this, [this](bool checked) { emit motionOffToggled(checked); });
	connect(BKG_TEMPLATE_CATEGORY, &BackgroundTemplateCategory::onJsonLoaded, this, [this]() {
		// JSON arrival changes the server tab set. Rebuild from metadata now;
		// each cell paints its placeholder until its thumbnail arrives.
		rebuildTabs();
		// The source may have been bound before JSON arrived. Resolve its saved
		// item's home tab again now that server groups are available; otherwise
		// rebuildTabs() leaves the picker on the first server tab.
		if (!m_selectedItemId.isEmpty()) {
			setSelectedItem(m_selectedItemId, true);
		}
		rebuildServerPages();
		// An item click can finish its resource archive before the downloaded JSON supplies
		// thumbnailUrl. Retry any such pending selection now that the item metadata is complete.
		for (const QString &itemId : std::as_const(m_pendingDownloadItemIds)) {
			const auto item = BKG_TEMPLATE_CATEGORY->findById(itemId);
			if (item.isValid() && !item.isDownloaded()) {
				// The resource archive was already requested by the click. Only retry the
				// metadata-dependent thumbnail here, avoiding an archive re-download loop when
				// the default JSON still has no thumbnail URL.
				BKG_TEMPLATE_CATEGORY->downloadItem(itemId, pls::rsm::ResourceType::Thumbnail);
			}
		}
	});
	connect(BKG_TEMPLATE_CATEGORY, &BackgroundTemplateCategory::onResourcesReady, this, &BackgroundTemplatePicker::onResourcesReady);
	connect(BKG_TEMPLATE_CATEGORY, &BackgroundTemplateCategory::onItemDownloaded, this, &BackgroundTemplatePicker::onItemDownloaded);
	connect(BKG_TEMPLATE_CATEGORY, &BackgroundTemplateCategory::onMyItemsChanged, this, [this]() {
		// MY is local state and must refresh independently of the server-provided tab set.
		rebuildKind(bkg::tab_kind_t::My);
		rebuildKind(bkg::tab_kind_t::Recent);
		applyHighlight();
	});

	// Build immediately from whatever category data is already available.
	rebuildTabs();
}

// RECENT first, every server group in category order next, MY last (bkg::is_server_tab_group).
QList<QPair<bkg::tab_kind_t, QString>> BackgroundTemplatePicker::desiredTabs() const
{
	QList<QPair<bkg::tab_kind_t, QString>> desired;
	desired.append({bkg::tab_kind_t::Recent, QString()});
	for (const QString &groupId : BKG_TEMPLATE_CATEGORY->serverGroupIds()) {
		desired.append({bkg::tab_kind_t::Server, groupId});
	}
	desired.append({bkg::tab_kind_t::My, BKG_GROUP_MY});
	return desired;
}

void BackgroundTemplatePicker::rebuildTabs()
{
	const QList<QPair<bkg::tab_kind_t, QString>> desired = desiredTabs();

	bool sameSet = desired.size() == m_tabs.size();
	for (qsizetype i = 0; sameSet && i < desired.size(); ++i) {
		sameSet = m_tabs[i].kind == desired[i].first && m_tabs[i].groupId == desired[i].second;
	}
	if (sameSet) {
		// JSON may have arrived after the dialog was shown. Re-run the geometry pass
		// after the current event has completed so the resolved font and viewport
		// width are reflected in the pill buttons.
		QTimer::singleShot(0, this, [this]() {
			equalizeTabWidths();
			updateTabScrollButtons();
		});
		return;
	}

	// Remember what the user was looking at, so a rebuild triggered by a completed download
	// does not throw them back to the default tab.
	const int previousIndex = m_tabGroup->checkedId();
	const bkg::tab_kind_t previousKind = (previousIndex >= 0 && previousIndex < m_tabs.size()) ? m_tabs[previousIndex].kind : bkg::tab_kind_t::Server;
	const QString previousGroupId = (previousIndex >= 0 && previousIndex < m_tabs.size()) ? m_tabs[previousIndex].groupId : QString();

	for (const TabPage &tab : m_tabs) {
		if (tab.tabButton) {
			m_tabGroup->removeButton(tab.tabButton);
			m_tabLayout->removeWidget(tab.tabButton);
			tab.tabButton->deleteLater();
		}
		if (tab.scroll) {
			m_stack->removeWidget(tab.scroll);
			tab.scroll->deleteLater();
		}
	}
	m_tabs.clear();

	for (const auto &[kind, groupId] : desired) {
		m_tabs.append(createTabPage(kind, groupId));
	}
	m_tabScrollContent->adjustSize();
	m_tabScrollArea->horizontalScrollBar()->setValue(0);
	equalizeTabWidths();
	QTimer::singleShot(0, this, [this]() {
		equalizeTabWidths();
		updateTabScrollButtons();
	});

	// Restore the previous tab; a server group that disappeared falls back to the default.
	int restored = (previousKind == bkg::tab_kind_t::Server) ? indexOfGroup(previousGroupId) : indexOfKind(previousKind);
	if (restored < 0) {
		const int firstServer = firstServerTabIndex();
		restored = firstServer >= 0 ? firstServer : indexOfKind(bkg::tab_kind_t::My);
	}

	// Build the active/restored page on open; MY is also built eagerly because its data is local.
	if (restored >= 0 && restored < m_tabs.size()) {
		if (auto *btn = m_tabGroup->button(restored)) {
			btn->setChecked(true);
		}
		m_stack->setCurrentIndex(restored);
		rebuildPage(restored);
		// Build MY eagerly as well. Its items are plugin-local and must be visible from the
		// cached fallback snapshot before the server category finishes downloading.
		const int myTab = indexOfKind(bkg::tab_kind_t::My);
		if (myTab >= 0 && myTab != restored) {
			rebuildPage(myTab);
		}
		applyHighlight();
		ensureTabButtonVisible(restored);
	}
}

BackgroundTemplatePicker::TabPage BackgroundTemplatePicker::createTabPage(bkg::tab_kind_t kind, const QString &groupId)
{
	TabPage tab;
	tab.kind = kind;
	tab.groupId = groupId;

	const int index = static_cast<int>(m_tabs.size());
	const bool isMy = kind == bkg::tab_kind_t::My;
	const bool isRecent = kind == bkg::tab_kind_t::Recent;
	const bool isServer = kind == bkg::tab_kind_t::Server;

	// Tab labels stay English in every application language, matching the original
	// virtual-background window where they were English SVG images (PLSMotionImageListView.css
	// "image: url(vbg-tab-*.svg)") and never went through the locale files. A
	// server group's label is its groupId, the only name the category json carries for a group.
	const QString label = isRecent ? QString::fromUtf8(bkg::kRecentGroupId.data(), static_cast<qsizetype>(bkg::kRecentGroupId.size())) : groupId;
	auto *btn = new SPPillTabButton(label, this);
	// The visible pill remains 35px high with a 17.5px radius; the extra vertical pixels keep
	// its antialiased top and bottom contours inside the QPushButton paint boundary.
	btn->setFixedHeight(37);
	btn->setObjectName(tabObjectName(kind, groupId));
	// The pill self-paints, so QSS only has to keep the widget background and the host theme's
	// QPushButton box off it. Keyed on this property rather than the object name, which is no
	// longer a fixed set (see bkg-template.css).
	btn->setProperty("bkgTabPill", true);
	m_tabGroup->addButton(btn, index);
	m_tabLayout->addWidget(btn);
	btn->installEventFilter(this);
	tab.tabButton = btn;

	auto *scroll = new QScrollArea(this);
	scroll->setWidgetResizable(true);
	scroll->setObjectName(QStringLiteral("bkgTabPage"));
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	scroll->setVerticalScrollBar(new SPScrollBar(Qt::Vertical, scroll));
	tab.scroll = scroll;

	auto *page = new QWidget(scroll);
	tab.pageLayout = new QVBoxLayout(page);
	tab.pageLayout->setContentsMargins(0, 0, 0, 0);
	tab.pageLayout->setSpacing(0);

	tab.gridHost = new QWidget(page);
	tab.grid = new QGridLayout(tab.gridHost);
	tab.grid->setContentsMargins(0, 0, 0, 0);
	tab.grid->setSpacing(12);
	tab.grid->setAlignment(Qt::AlignTop | Qt::AlignLeft);
	tab.pageLayout->addWidget(tab.gridHost);

	if (isMy) {
		tab.deleteAllButton = new QPushButton(QString::fromUtf8(obs_module_text("VirtualBackground.DeleteAll")), page);
		tab.deleteAllButton->setObjectName(QStringLiteral("bkgDeleteAll"));
		tab.deleteAllButton->setCursor(Qt::PointingHandCursor);

		tab.deleteAllButton->setFixedHeight(16);
		tab.deleteAllButton->hide();
		connect(tab.deleteAllButton, &QPushButton::clicked, this, &BackgroundTemplatePicker::onDeleteAllRequested);
		tab.pageLayout->addWidget(tab.deleteAllButton, 0, Qt::AlignLeft);
	}

	if (isRecent || isMy) {
		tab.emptyHost = makeEmptyState(isMy, isMy ? "VirtualBackground.MyList.NoData" : "VirtualBackground.Recent.NoData");
		tab.emptyHost->setParent(page);
		tab.emptyHost->hide();
		tab.pageLayout->addWidget(tab.emptyHost, 1);
	}

	if (isServer) {
		tab.loadingHost = makeLoadingHost();
		tab.loadingHost->setParent(page);
		tab.loadingHost->hide();
		tab.pageLayout->addWidget(tab.loadingHost, 1);

		tab.retryHost = makeRetryHost();
		tab.retryHost->setParent(page);
		tab.retryHost->hide();
		tab.pageLayout->addWidget(tab.retryHost, 1);
	}

	tab.pageLayout->addStretch(1);
	scroll->setWidget(page);
	m_stack->insertWidget(index, scroll);
	return tab;
}

void BackgroundTemplatePicker::equalizeTabWidths()
{
	// No width equalization: each tab adapts to its own label (SPPillTabButton sets a natural
	// minimum of label + padding), capped at 160px with elision inside the pill. A forced common
	// width here would override the per-label minimum and collapse every tab to the narrowest
	// common width (e.g. 70px) -- the opposite of the "no minimum, natural-fit" requirement.
	constexpr int kTabMaxWidth = 160;

	for (const TabPage &tab : m_tabs) {
		if (!tab.tabButton) {
			continue;
		}
		// The raw sizeHint alone is shrunk by the cascaded Components.css QPushButton padding:0,
		// so lean on the pill's own label-driven minimum. Just re-asserting min/max lets the row
		// reflow each pill to its natural width after a rebuild.
		tab.tabButton->setMinimumWidth(qMax(tab.tabButton->sizeHint().width(), tab.tabButton->minimumWidth()));
		tab.tabButton->setMaximumWidth(kTabMaxWidth);
	}
	m_tabScrollContent->adjustSize();
	updateTabScrollButtons();
}

void BackgroundTemplatePicker::updateTabScrollButtons()
{
	if (!m_tabScrollArea || !m_tabLeftArrow || !m_tabRightArrow) {
		return;
	}

	QScrollBar *bar = m_tabScrollArea->horizontalScrollBar();
	const bool canScrollLeft = bar->value() > bar->minimum();
	const bool canScrollRight = bar->value() < bar->maximum();
	m_tabLeftArrow->setVisible(canScrollLeft);
	m_tabRightArrow->setVisible(canScrollRight);
}

void BackgroundTemplatePicker::scrollTabs(int direction)
{
	if (!m_tabScrollArea || direction == 0) {
		return;
	}

	QScrollBar *bar = m_tabScrollArea->horizontalScrollBar();
	const int page = qMax(1, m_tabScrollArea->viewport()->width());
	bar->setValue(bar->value() + direction * page);
}

void BackgroundTemplatePicker::ensureTabButtonVisible(int tab)
{
	if (!m_tabScrollArea || tab < 0 || tab >= m_tabs.size()) {
		return;
	}
	QAbstractButton *btn = m_tabGroup ? m_tabGroup->button(tab) : nullptr;
	if (!btn) {
		return;
	}
	// Force the row's layout so btn->x()/width() are current: the tab switch can have rebuilt the
	// row in the same frame (rebuildTabs/importFiles) or run before the first show (dialog open).
	if (m_tabLayout) {
		m_tabLayout->activate();
	}

	QScrollBar *bar = m_tabScrollArea->horizontalScrollBar();
	for (int attempt = 0; attempt < 2; ++attempt) {
		// Showing the left/right arrow changes the top-row layout and therefore the scroll area's
		// viewport width. Re-activate the parent layout before measuring, otherwise the selected tab
		// can be positioned using the old viewport and remain clipped behind the right arrow.
		updateTabScrollButtons();
		if (layout()) {
			layout()->activate();
		}

		const int viewportW = m_tabScrollArea->viewport()->width();
		const int currentScroll = bar->value();
		const int buttonLeft = btn->x();
		const int buttonRight = buttonLeft + btn->width();
		const int visibleLeft = currentScroll;
		const int visibleRight = currentScroll + viewportW;
		int targetScroll = currentScroll;
		if (buttonLeft < visibleLeft) {
			targetScroll = buttonLeft;
		} else if (buttonRight > visibleRight) {
			targetScroll = buttonRight - viewportW;
		}
		targetScroll = qBound(bar->minimum(), targetScroll, bar->maximum());
		if (targetScroll == currentScroll) {
			break;
		}
		bar->setValue(targetScroll);
	}
}

int BackgroundTemplatePicker::indexOfKind(bkg::tab_kind_t kind) const
{
	for (qsizetype i = 0; i < m_tabs.size(); ++i) {
		if (m_tabs[i].kind == kind) {
			return static_cast<int>(i);
		}
	}
	return -1;
}

int BackgroundTemplatePicker::indexOfGroup(const QString &groupId) const
{
	if (groupId.isEmpty()) {
		return -1;
	}
	for (qsizetype i = 0; i < m_tabs.size(); ++i) {
		if (m_tabs[i].groupId == groupId) {
			return static_cast<int>(i);
		}
	}
	return -1;
}

int BackgroundTemplatePicker::firstServerTabIndex() const
{
	return indexOfKind(bkg::tab_kind_t::Server);
}

void BackgroundTemplatePicker::rebuildKind(bkg::tab_kind_t kind)
{
	if (const int tab = indexOfKind(kind); tab >= 0) {
		if (m_stack && m_stack->currentIndex() == tab) {
			rebuildPage(tab);
		} else if (tab < m_tabs.size()) {
			m_tabs[tab].built = false;
		}
	}
}

void BackgroundTemplatePicker::rebuildServerPages()
{
	for (qsizetype i = 0; i < m_tabs.size(); ++i) {
		if (m_tabs[i].kind == bkg::tab_kind_t::Server) {
			if (m_stack && m_stack->currentIndex() == static_cast<int>(i)) {
				rebuildPage(static_cast<int>(i));
			} else {
				m_tabs[i].built = false;
			}
		}
	}
}

bool BackgroundTemplatePicker::event(QEvent *event)
{
	const bool dpiChanged = event->type() == QEvent::DevicePixelRatioChange;
	const bool handled = QWidget::event(event);
	if (dpiChanged && !m_dpiRefreshPending) {
		m_dpiRefreshPending = true;
		QTimer::singleShot(0, this, [this]() {
			pls_flush_style(m_motionOff);
			pls_flush_style(m_tabLeftArrow);
			pls_flush_style(m_tabRightArrow);
			pls_flush_style(m_tabScrollArea);
			reserveLocalizedTextWidths();
			updateGeometry();
			equalizeTabWidths();
			if (layout()) {
				layout()->invalidate();
				layout()->activate();
			}
			updateTabScrollButtons();
			if (layout()) {
				layout()->invalidate();
				layout()->activate();
			}
			m_thumbnailLoadGeneration->fetch_add(1, std::memory_order_relaxed);
			m_pendingThumbnailCells.clear();
			BKG_TEMPLATE_CATEGORY->clearThumbnailCache();
			for (TabPage &tab : m_tabs) {
				tab.built = false;
			}
			const int currentTab = m_stack ? m_stack->currentIndex() : -1;
			if (currentTab >= 0) {
				rebuildPage(currentTab);
			}
			ensureTabButtonVisible(m_stack->currentIndex());
			update();
			m_dpiRefreshPending = false;
		});
	}
	return handled;
}

void BackgroundTemplatePicker::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	if (!m_textWidthsReserved) {
		m_textWidthsReserved = true;
		reserveLocalizedTextWidths();
	}
	// rebuildTabs() sizes the row against whatever width() reports at the time, which during
	// buildUi() is still the default rather than the dialog's -- so the overflow fallback can
	// only make a real decision once the picker has been laid out inside the dialog.
	equalizeTabWidths();
	updateTabScrollButtons();
	// Double-clicking a source opens the dialog and binds it before the picker is shown with the
	// dialog's real width, so the home-tab pill chosen by setSelectedItem() may have been scrolled
	// out or clipped. Once laid out here, bring the selected tab's button back into view.
	ensureTabButtonVisible(m_stack->currentIndex());
}

void BackgroundTemplatePicker::resizeEvent(QResizeEvent *event)
{
	QWidget::resizeEvent(event);
	equalizeTabWidths();
}

bool BackgroundTemplatePicker::eventFilter(QObject *watched, QEvent *event)
{
	if (!m_tabScrollArea) {
		return QWidget::eventFilter(watched, event);
	}
	const bool isTabScrollObject = watched == m_tabScrollContent || watched == m_tabScrollArea->viewport() ||
		(watched && qobject_cast<QAbstractButton *>(watched) && m_tabGroup && m_tabGroup->buttons().contains(qobject_cast<QAbstractButton *>(watched)));
	if (!isTabScrollObject || !m_tabScrollArea) {
		return QWidget::eventFilter(watched, event);
	}

	QScrollBar *bar = m_tabScrollArea->horizontalScrollBar();
	switch (event->type()) {
	case QEvent::MouseButtonPress: {
		auto *mouseEvent = static_cast<QMouseEvent *>(event);
		if (mouseEvent->button() == Qt::LeftButton) {
			m_tabDragStart = mouseEvent->globalPosition().toPoint();
			m_tabDragScrollValue = bar->value();
			m_tabDragging = false;
		}
		break;
	}
	case QEvent::MouseMove: {
		auto *mouseEvent = static_cast<QMouseEvent *>(event);
		if (!(mouseEvent->buttons() & Qt::LeftButton)) {
			break;
		}
		const int delta = mouseEvent->globalPosition().toPoint().x() - m_tabDragStart.x();
		if (!m_tabDragging && qAbs(delta) >= QApplication::startDragDistance()) {
			m_tabDragging = true;
		}
		if (m_tabDragging) {
			bar->setValue(m_tabDragScrollValue - delta);
			return true;
		}
		break;
	}
	case QEvent::MouseButtonRelease:
		if (m_tabDragging) {
			m_tabDragging = false;
			return true;
		}
		m_tabDragging = false;
		break;
	case QEvent::Wheel: {
		auto *wheelEvent = static_cast<QWheelEvent *>(event);
		int delta = wheelEvent->pixelDelta().x();
		if (delta == 0) {
			delta = wheelEvent->angleDelta().x();
		}
		if (delta == 0) {
			delta = wheelEvent->pixelDelta().y();
		}
		if (delta == 0) {
			delta = wheelEvent->angleDelta().y();
		}
		if (delta != 0) {
			bar->setValue(bar->value() - delta);
			return true;
		}
		break;
	}
	default:
		break;
	}

	return QWidget::eventFilter(watched, event);
}

// Runs on first show rather than in buildUi(): the dialog only adds this picker as its content
// widget after construction, so the Components.css font that the labels are measured against is
// not resolved yet while buildUi() runs.
void BackgroundTemplatePicker::reserveLocalizedTextWidths()
{
	if (m_motionOff) {
		// Indicator width and label spacing come from the style rather than the 15/10 that
		// Components.css happens to declare, so a theme changing either cannot clip the label.
		const int indicatorWidth = m_motionOff->style()->pixelMetric(QStyle::PM_IndicatorWidth, nullptr, m_motionOff);
		const int labelSpacing = m_motionOff->style()->pixelMetric(QStyle::PM_CheckBoxLabelSpacing, nullptr, m_motionOff);
		reserveTextWidth(m_motionOff, m_motionOff->text(), indicatorWidth + labelSpacing + kTextWidthSlack);
	}
	if (const int myTab = indexOfKind(bkg::tab_kind_t::My); myTab >= 0 && m_tabs[myTab].deleteAllButton) {
		// Styled padding:0, so it has no slack of its own to absorb a translation wider than
		// the metrics predicted.
		QPushButton *deleteAll = m_tabs[myTab].deleteAllButton;
		reserveTextWidth(deleteAll, deleteAll->text(), kTextWidthSlack);
	}
}

// The first server tab, i.e. whichever group the category lists first -- PRISM today, but nothing
// here depends on that. With no server group at all (never loaded, or the server served none),
// default to MY so local imports remain immediately available.
void BackgroundTemplatePicker::resetToDefaultTab()
{
	if (m_tabs.isEmpty()) {
		return;
	}
	const int firstServer = firstServerTabIndex();
	const int tab = firstServer >= 0 ? firstServer : indexOfKind(bkg::tab_kind_t::My);
	if (auto *btn = m_tabGroup->button(tab)) {
		btn->setChecked(true);
	}
	m_stack->setCurrentIndex(tab);
	if (!m_tabs[tab].built) {
		rebuildPage(tab);
	}
	ensureTabButtonVisible(tab);
}

QList<BackgroundTemplateItem> BackgroundTemplatePicker::itemsForTab(int tab) const
{
	if (tab < 0 || tab >= m_tabs.size()) {
		return {};
	}
	switch (m_tabs[tab].kind) {
	case bkg::tab_kind_t::Recent:
		return BKG_TEMPLATE_CATEGORY->recentItems();
	case bkg::tab_kind_t::My:
		return BKG_TEMPLATE_CATEGORY->myItems();
	case bkg::tab_kind_t::Server:
		return BKG_TEMPLATE_CATEGORY->itemsForGroup(m_tabs[tab].groupId);
	}
	return {};
}

void BackgroundTemplatePicker::rebuildPage(int tab)
{
	if (tab < 0 || tab >= m_tabs.size()) {
		return;
	}
	m_tabs[tab].built = true;
	// A copy of the handles, not a reference into m_tabs: a nested event loop (pls_alert_view)
	// can let onResourcesReady() run rebuildTabs() -- which clears m_tabs -- while this frame is
	// still live, and the copy only ever calls setters on the widgets it points at.
	const TabPage page = m_tabs[tab];
	QGridLayout *grid = page.grid;
	if (!grid) {
		return;
	}

	while (QLayoutItem *li = grid->takeAt(0)) {
		if (QWidget *w = li->widget()) {
			if (auto *cell = qobject_cast<BackgroundTemplateCell *>(w)) {
				auto pending = m_pendingThumbnailCells.find(cell->itemId());
				if (pending != m_pendingThumbnailCells.end()) {
					// Keep the entry itself to mark the download or decode still in flight.
					pending.value().removeIf([cell](const auto &waiting) { return !waiting || waiting.data() == cell; });
				}
			}
			w->deleteLater();
		}
		delete li;
	}

	const QList<BackgroundTemplateItem> items = itemsForTab(tab);
	const bool hasItems = !items.isEmpty();
	const bool isMy = page.kind == bkg::tab_kind_t::My;
	const bool showEmpty = page.kind != bkg::tab_kind_t::Server && !hasItems;

	if (page.emptyHost) {
		page.emptyHost->setVisible(showEmpty);
	}

	// Server tabs: loading while their resources download, retry when a finished
	// download left the list empty (original PLSPrismListView loading/retry states).
	bool showLoadingOrRetry = false;
	if (page.kind == bkg::tab_kind_t::Server) {
		const auto state = BKG_TEMPLATE_CATEGORY->downloadState();
		const bool showLoading = !hasItems && (state == BackgroundTemplateCategory::DownloadState::Downloading || state == BackgroundTemplateCategory::DownloadState::NotStarted);
		const bool showRetry = !hasItems && !showLoading;
		if (page.loadingHost) {
			page.loadingHost->setVisible(showLoading);
		}
		if (page.retryHost) {
			page.retryHost->setVisible(showRetry);
		}
		showLoadingOrRetry = showLoading || showRetry;
	}

	const bool fullHostShown = showEmpty || showLoadingOrRetry;
	// Hide the grid host whenever a full-height state (empty/loading/retry) shows, so a
	// just-cleared grid (and its deleteLater-pending cells) can't retain height and push
	// the state down as items are added/removed.
	if (page.gridHost) {
		page.gridHost->setVisible(!fullHostShown);
	}
	if (QVBoxLayout *pageBox = page.pageLayout) {
		pageBox->setStretch(pageBox->count() - 1, fullHostShown ? 0 : 1);
	}
	if (page.deleteAllButton) {
		page.deleteAllButton->setVisible(hasItems);
	}
	if (fullHostShown) {
		return;
	}

	int index = 0;
	const qreal devicePixelRatio = devicePixelRatioF();
	auto trackPendingCell = [this](const QString &itemId, BackgroundTemplateCell *cell) {
		auto &cells = m_pendingThumbnailCells[itemId];
		cells.removeIf([](const auto &pendingCell) { return pendingCell.isNull(); });
		cells.append(cell);
	};
	auto place = [&](QWidget *w) {
		grid->addWidget(w, index / kGridColumns, index % kGridColumns);
		++index;
	};

	if (isMy) {
		// The "+" glyph lights up #BABABA -> #FFF -> #444 with the cell background, as in the
		// original (see AddCellButton). The object name differs from the empty-state 58x58 round
		// button so the two do not share QSS rules.
		auto *add = new AddCellButton(QStringLiteral("prism-bkg-template:images/virtual/icon-addsource-default.svg"),
					      QStringLiteral("prism-bkg-template:images/virtual/icon-addsource-over.svg"), QStringLiteral("prism-bkg-template:images/virtual/icon-addsource-click.svg"),
					      QSize(44, 43), page.gridHost);
		add->setObjectName(QStringLiteral("bkgAddCellButton"));
		add->setCursor(Qt::PointingHandCursor);
		add->setFixedSize(kCellWidth, kCellHeight);
		connect(add, &QAbstractButton::clicked, this, &BackgroundTemplatePicker::chooseLocalFiles);
		place(add);

		repairMissingThumbnails(items);
	}

	for (const BackgroundTemplateItem &item : items) {
		auto *cell = new BackgroundTemplateCell(item, page.gridHost);
		cell->setFixedSize(kCellWidth, kCellHeight);
		cell->setChecked(item.itemId == m_selectedItemId);
		cell->setLoading(m_loadingCells.contains(item.itemId));
		connect(cell, &QAbstractButton::clicked, this, [this, cell]() { onCellClicked(cell); });
		connect(cell, &BackgroundTemplateCell::deleteClicked, this, &BackgroundTemplatePicker::onDeleteRequested);
		place(cell);
		if ((item.thumbnailImage.isNull() || item.thumbnailDevicePixelRatio < devicePixelRatio) && !item.thumbnailPath.isEmpty()) {
			const bool needsLoad = !m_pendingThumbnailCells.contains(item.itemId);
			trackPendingCell(item.itemId, cell);
			if (needsLoad) {
				loadThumbnailAsync(item.itemId, item.thumbnailPath);
			}
		} else if (item.isRemote() && item.thumbnailPath.isEmpty()) {
			// Keep the current cell associated with the download. The category callback may arrive
			// after this page has been built, so without this entry the new thumbnail is only visible
			// after closing and reopening the dialog.
			trackPendingCell(item.itemId, cell);
			if (!m_thumbnailDownloadRequested.contains(item.itemId)) {
				m_thumbnailDownloadRequested.insert(item.itemId);
				BKG_TEMPLATE_CATEGORY->downloadItem(item.itemId, pls::rsm::ResourceType::Thumbnail);
			}
		}
	}
}

QWidget *BackgroundTemplatePicker::makeEmptyState(bool withAddButton, const char *tipKey)
{
	auto *host = new QWidget;
	auto *box = new QVBoxLayout(host);
	box->setContentsMargins(0, 0, 0, 0);
	box->setSpacing(0);
	box->addSpacing(30);
	box->addStretch(1);

	if (withAddButton) {
		auto *add = new HoverIconButton(host);
		add->setObjectName(QStringLiteral("bkgAddButton"));
		add->setCursor(Qt::PointingHandCursor);
		add->setFixedSize(58, 58);

		add->setIcons(QStringLiteral("prism-bkg-template:images/virtual/btn-vbg-add-media-normal.svg"), QStringLiteral("prism-bkg-template:images/virtual/btn-vbg-add-media-over.svg"),
			      QSize(58, 58), QStringLiteral("prism-bkg-template:images/virtual/btn-vbg-add-media-click.svg"));
		connect(add, &QPushButton::clicked, this, &BackgroundTemplatePicker::chooseLocalFiles);
		box->addWidget(add, 0, Qt::AlignHCenter);
		box->addSpacing(27);
	}

	auto *tip = new QLabel(host);

	QString text = QString::fromUtf8(obs_module_text(tipKey));
	text.replace(QStringLiteral("\\n"), QStringLiteral("\n"));
	tip->setText(text);
	tip->setObjectName(QStringLiteral("bkgEmptyTip"));
	tip->setAlignment(Qt::AlignHCenter);
	tip->setWordWrap(true);
	// Added without a layout alignment on purpose: an alignment shrinks a word-wrapped QLabel to
	// its own heuristic sizeHint width, which re-wraps the first ini line and leaves the label one
	// line short of the text, clipping the tail (, seen in id-ID and vi-VN). The
	// original PLSMyMotionListView.ui likewise puts this label in a layout with no alignment, so it
	// spans the full row width; the text stays centered through setAlignment above.
	box->addWidget(tip);

	box->addStretch(1);

	box->addSpacing(74);

	return host;
}

// Loading state for the PRISM/FREE lists while their resources download (original
// PLSPrismListView loadingBG). PLSTextLoadingView is libprism's spinner view.
QWidget *BackgroundTemplatePicker::makeLoadingHost()
{
	auto *host = new QWidget;
	auto *box = new QVBoxLayout(host);
	box->setContentsMargins(0, 0, 0, 0);
	box->addStretch(1);
	box->addWidget(new PLSTextLoadingView(QString(), host), 0, Qt::AlignHCenter);
	box->addStretch(1);
	box->addSpacing(74);
	return host;
}

// Retry state shown when a PRISM/FREE download finished with no items (failed or
// empty), mirroring the original emptyWidget + retryButton.
QWidget *BackgroundTemplatePicker::makeRetryHost()
{
	auto *host = new QWidget;
	auto *box = new QVBoxLayout(host);
	box->setContentsMargins(0, 0, 0, 0);
	box->setSpacing(14);
	box->addStretch(1);

	auto *tip = new QLabel(host);
	tip->setObjectName(QStringLiteral("bkgEmptyTip"));
	tip->setAlignment(Qt::AlignHCenter);
	// This is a single short one-line sentence in every supported language (unlike the two-line,
	// explicit-\n tips in makeEmptyState()); the picker's grid content is wide enough that it never
	// needs to wrap. Leaving wordWrap on relies on QLabel's heightForWidth being computed correctly
	// on first layout inside a QScrollArea, which is not reliable here and was clipping the wrapped
	// second line off entirely (the label's own rect stayed single-line tall).
	tip->setText(QString::fromUtf8(obs_module_text("VirtualBackground.Prism.NoData")));
	box->addWidget(tip, 0, Qt::AlignHCenter);

	auto *retry = new QPushButton(host);
	retry->setObjectName(QStringLiteral("bkgRetryButton"));
	retry->setCursor(Qt::PointingHandCursor);
	retry->setText(QString::fromUtf8(obs_module_text("VirtualBackground.Retry")));
	connect(retry, &QPushButton::clicked, this, &BackgroundTemplatePicker::onRetryDownload);
	box->addWidget(retry, 0, Qt::AlignHCenter);

	box->addStretch(1);
	box->addSpacing(74);
	return host;
}

void BackgroundTemplatePicker::onRetryDownload()
{
	m_userRetryPending = true;
	BKG_TEMPLATE_CATEGORY->ensureDownloaded();
	rebuildServerPages();
}

void BackgroundTemplatePicker::onResourcesReady(bool ok)
{
	if (!ok && !m_pendingDownloadItemIds.isEmpty()) {
		m_pendingDownloadItemIds.clear();
		for (auto cell : std::as_const(m_loadingCells)) {
			if (cell) {
				cell->setLoading(false);
			}
		}
		m_loadingCells.clear();
		pls_alert_view(this, moduleText("VirtualBackground.Alert.Title"), moduleText("VirtualBackground.NetworkError"), {{QDialogButtonBox::Ok, moduleText("VirtualBackground.OK")}},
			       QDialogButtonBox::Ok);
	}

	// The download that just finished is also what decides the tab set: the first build ran off
	// the cached virtual_bg.json, so a group the server added since only becomes a tab here.
	rebuildTabs();

	if (!m_userRetryPending) {
		return;
	}
	m_userRetryPending = false;

	// A user-triggered retry that still leaves every server list empty gets an explicit alert;
	// this is equivalent to "the Retry state is still showing" (see rebuildPage's showRetry
	// condition), so no separate ok/state check is needed here.
	bool anyServerItems = false;
	for (qsizetype i = 0; !anyServerItems && i < m_tabs.size(); ++i) {
		anyServerItems = m_tabs[i].kind == bkg::tab_kind_t::Server && !itemsForTab(static_cast<int>(i)).isEmpty();
	}
	if (!anyServerItems) {
		pls_alert_view(this, moduleText("VirtualBackground.Alert.Title"), moduleText("VirtualBackground.NetworkError"), {{QDialogButtonBox::Ok, moduleText("VirtualBackground.OK")}},
			       QDialogButtonBox::Ok);
	}
}

void BackgroundTemplatePicker::onItemDownloaded(const QString &itemId, bool ok)
{
	m_thumbnailDownloadRequested.remove(itemId);
	if (m_pendingThumbnailCells.contains(itemId)) {
		const auto item = BKG_TEMPLATE_CATEGORY->findById(itemId);
		if (!item.thumbnailPath.isEmpty()) {
			loadThumbnailAsync(itemId, item.thumbnailPath);
		}
	}
	if (!m_pendingDownloadItemIds.contains(itemId)) {
		return;
	}

	const BackgroundTemplateItem item = BKG_TEMPLATE_CATEGORY->findById(itemId);
	const bool resourcePresent = QFileInfo(item.filePath).isFile();
	const bool staticImagePresent = QFileInfo(item.imageFilePath).isFile();
	const bool resourceReady = item.itemType == 1 ? staticImagePresent : (resourcePresent && staticImagePresent);
	if (!ok && !resourceReady) {
		finishItemDownload(itemId);
		return;
	}

	// A resource is usable independently of the thumbnail. Static items only need
	// their decoded image; motion items additionally need the downloaded media file.
	if (!resourceReady) {
		return;
	}

	finishItemDownload(itemId);
	if (m_pendingApplyItemId != itemId) {
		return;
	}
	m_pendingApplyItemId.clear();
	setItemLoading(itemId, false);
	m_selectedItemId = itemId;
	applyHighlight();
	updateMotionOffEnabled(item);
	emit itemSelected(item);
}

void BackgroundTemplatePicker::setItemLoading(const QString &itemId, bool loading)
{
	// A JSON/resource refresh can rebuild a page while a download is in flight. In that case
	// m_loadingCells may still point at the deleted Cell, so clear the state by item id on the
	// currently visible/rebuilt cells instead of relying on the old pointer.
	for (const TabPage &tab : m_tabs) {
		if (!tab.gridHost) {
			continue;
		}
		for (BackgroundTemplateCell *cell : tab.gridHost->findChildren<BackgroundTemplateCell *>()) {
			if (cell && cell->itemId() == itemId) {
				cell->setLoading(loading);
			}
		}
	}
	m_loadingCells.remove(itemId);
}

void BackgroundTemplatePicker::reloadAll()
{
	// A reload follows a category change, which can also have changed the group set.
	rebuildTabs();
	// Invalidate pages without rebuilding them all on the UI thread. The current page is refreshed
	// immediately; other pages are rebuilt when the user activates them.
	for (TabPage &tab : m_tabs) {
		tab.built = false;
	}
	const int current = m_stack ? m_stack->currentIndex() : -1;
	if (current >= 0) {
		rebuildPage(current);
	}
	applyHighlight();
}

void BackgroundTemplatePicker::refreshRecent()
{
	rebuildKind(bkg::tab_kind_t::Recent);
	applyHighlight();
}

void BackgroundTemplatePicker::applyHighlight()
{
	for (const TabPage &tab : m_tabs) {
		if (!tab.gridHost) {
			continue;
		}
		const auto cells = tab.gridHost->findChildren<BackgroundTemplateCell *>();
		for (BackgroundTemplateCell *cell : cells) {
			cell->setChecked(cell->itemId() == m_selectedItemId);
		}
	}
}

void BackgroundTemplatePicker::onCellClicked(BackgroundTemplateCell *cell)
{
	if (!cell) {
		return;
	}
	// Only the most recently clicked remote item may be applied. Older downloads may still
	// finish, but their callbacks are ignored once this selection replaces them.
	cancelPendingSelection();
	const BackgroundTemplateItem &item = cell->item();
	if (item.groupId == BKG_GROUP_MY && !QFileInfo(item.filePath).isFile()) {
		pls_alert_view(this, moduleText("VirtualBackground.Alert.Title"), moduleText("VirtualBackground.Prism.NoData"), {{QDialogButtonBox::Ok, moduleText("VirtualBackground.OK")}},
			       QDialogButtonBox::Ok);
		applyHighlight();
		return;
	}
	if (item.isRemote() && !item.isDownloaded()) {
		if (item.canDelete) {
			cell->setChecked(false);
			applyHighlight();
			return;
		}
		m_pendingApplyItemId = cell->itemId();
		if (m_pendingDownloadItemIds.contains(cell->itemId())) {
			cell->setChecked(false);
			applyHighlight();
			return;
		}
		m_pendingDownloadItemIds.insert(cell->itemId());
		m_loadingCells.insert(cell->itemId(), cell);
		cell->setLoading(true);
		// The clicked item is only a pending target. Keep the currently applied
		// item selected until the new resource is actually ready.
		cell->setChecked(false);
		applyHighlight();
		const bool hasThumbnail = QFileInfo(item.thumbnailPath).isFile();
		if (hasThumbnail) {
			BKG_TEMPLATE_CATEGORY->downloadItem(cell->itemId(), pls::rsm::ResourceType::Resource);
		} else {
			BKG_TEMPLATE_CATEGORY->downloadItem(cell->itemId(), pls::rsm::ResourceType::Thumbnail);
			BKG_TEMPLATE_CATEGORY->downloadItem(cell->itemId(), pls::rsm::ResourceType::Resource);
		}
		return;
	}

	m_selectedItemId = cell->itemId();
	applyHighlight();
	updateMotionOffEnabled(item);
	emit itemSelected(item);
}

void BackgroundTemplatePicker::cancelPendingSelection()
{
	// A tab switch cancels only deferred auto-apply. Existing downloads and
	// their per-item loading indicators continue until libresource reports completion or failure.
	m_pendingApplyItemId.clear();
}

void BackgroundTemplatePicker::finishItemDownload(const QString &itemId)
{
	m_pendingDownloadItemIds.remove(itemId);
	setItemLoading(itemId, false);
}

void BackgroundTemplatePicker::updateMotionOffEnabled(const BackgroundTemplateItem &selected)
{
	// Original CategoryVirtualTemplate::isMotionEnabled(): motion type AND the item is a served
	// resource — so a motion item selected on the RECENT tab still enables the checkbox (its
	// groupId there is "recent"), while MY imports never do. The original spelled "served" as
	// "belongs to the PRISM group"; with the groups now dynamic the test is the item's own
	// remote flag, which every server group's items carry and no custom item does.
	m_selectedIsPrismMotion = selected.isMotion() && selected.isRemote();
	m_motionOff->setEnabled(m_selectedIsPrismMotion);
}

void BackgroundTemplatePicker::setSelectedItem(const QString &itemId, bool selectHomeTab)
{
	m_selectedItemId = itemId;
	m_homeTabSelectionPending = selectHomeTab && !itemId.isEmpty();
	m_homeTabSelectionResolved = false;
	const BackgroundTemplateItem selected = itemId.isEmpty() ? BackgroundTemplateItem() : BKG_TEMPLATE_CATEGORY->findById(itemId);

	if (selectHomeTab && !itemId.isEmpty()) {
		// Open on the item's home tab (a server group or MY), not RECENT: a recently-used
		// item also appears in RECENT, so including it here would always land there. Resolve
		// the item once instead of rebuilding every tab's item list on each source switch.
		const int tab = homeTabIndex(selected);
		if (tab >= 0) {
			if (auto *btn = m_tabGroup->button(tab)) {
				btn->setChecked(true);
			}
			m_stack->setCurrentIndex(tab);
			if (!m_tabs[tab].built) {
				rebuildPage(tab);
			}
			// The checked pill must be visible: source switching can land on a tab that is
			// scrolled out of the row, and an off-screen selection reads as "no switch"
			//.
			ensureTabButtonVisible(tab);
			m_homeTabSelectionResolved = true;
		}
	}

	applyHighlight();
	updateMotionOffEnabled(selected);
}

bool BackgroundTemplatePicker::isSelectedItemHomeTab() const
{
	if (!m_homeTabSelectionPending || m_selectedItemId.isEmpty() || !m_stack) {
		return false;
	}

	if (!m_homeTabSelectionResolved) {
		return true;
	}

	const BackgroundTemplateItem item = BKG_TEMPLATE_CATEGORY->findById(m_selectedItemId);
	if (item.itemId.isEmpty()) {
		return false;
	}
	const int homeTab = homeTabIndex(item);
	return homeTab >= 0 && m_stack->currentIndex() == homeTab;
}

int BackgroundTemplatePicker::homeTabIndex(const BackgroundTemplateItem &item) const
{
	if (item.itemId.isEmpty()) {
		return -1;
	}
	return item.isRemote() ? indexOfGroup(item.groupId) : indexOfKind(bkg::tab_kind_t::My);
}

void BackgroundTemplatePicker::setMotionOff(bool off)
{
	QSignalBlocker blocker(m_motionOff);
	m_motionOff->setChecked(off);
}

bool BackgroundTemplatePicker::motionOff() const
{
	return m_motionOff->isChecked();
}

void BackgroundTemplatePicker::onDeleteRequested(const QString &itemId)
{
	const int recentTab = indexOfKind(bkg::tab_kind_t::Recent);
	if (recentTab >= 0 && m_stack->currentIndex() == recentTab) {
		// RECENT only records recent usage of an item that itself lives in another group (a
		// server group or MY); deleting the RECENT entry must only drop that usage record, and
		// must never delete the underlying resource or touch a source currently using it.
		BKG_TEMPLATE_CATEGORY->removeRecentItem(itemId);
		rebuildKind(bkg::tab_kind_t::Recent);
		applyHighlight();
		return;
	}

	const BackgroundTemplateItem item = BKG_TEMPLATE_CATEGORY->findById(itemId);
	std::list<OBSSourceAutoRelease> inUse = sourcesUsingItem(itemId);

	if (!inUse.empty()) {
		if (!confirmAlert(this, moduleText("VirtualBackground.Delete.UsingConfirm"))) {
			return;
		}
	} else {
		if (!confirmAlert(this, moduleText("VirtualBackground.Delete.Confirm"))) {
			return;
		}
	}

	BKG_TEMPLATE_CATEGORY->removeMyItem(itemId);
	m_pendingThumbnailCells.remove(itemId);
	removeThumbnailFile(item.thumbnailPath);
	for (const OBSSourceAutoRelease &src : inUse) {
		clearSourceBackground(src);
	}
	if (m_selectedItemId == itemId) {
		m_selectedItemId.clear();
	}
	rebuildKind(bkg::tab_kind_t::My);
	rebuildKind(bkg::tab_kind_t::Recent);
	applyHighlight();
}

void BackgroundTemplatePicker::onDeleteAllRequested()
{
	const QList<BackgroundTemplateItem> myItems = BKG_TEMPLATE_CATEGORY->myItems();
	if (myItems.isEmpty()) {
		return;
	}

	if (!confirmAlert(this, moduleText("VirtualBackground.DeleteAllConfirm"))) {
		return;
	}

	bool clearedSelection = false;
	for (const BackgroundTemplateItem &it : myItems) {
		std::list<OBSSourceAutoRelease> inUse = sourcesUsingItem(it.itemId);
		for (const OBSSourceAutoRelease &src : inUse) {
			clearSourceBackground(src);
		}
		if (it.itemId == m_selectedItemId) {
			clearedSelection = true;
		}
		BKG_TEMPLATE_CATEGORY->removeMyItem(it.itemId);
		m_pendingThumbnailCells.remove(it.itemId);
		removeThumbnailFile(it.thumbnailPath);
	}
	if (clearedSelection) {
		m_selectedItemId.clear();
	}
	rebuildKind(bkg::tab_kind_t::My);
	rebuildKind(bkg::tab_kind_t::Recent);
	applyHighlight();
}

void BackgroundTemplatePicker::chooseLocalFiles()
{
	const QString filter = QStringLiteral("Background Files (*.bmp *.tga *.png *.jpg *.jpeg *.gif *.jfif *.psd *.mp4 *.ts *.mov *.flv *.mkv *.avi *.webm)");
	const QStringList files = QFileDialog::getOpenFileNames(this, QString(), QString(), filter);
	if (!files.isEmpty()) {
		importFiles(files);
	}
}

void BackgroundTemplatePicker::importFiles(const QStringList &files)
{
	const QString base = pls::rsm::getAppDataPath(QStringLiteral("virtual_bg/"));
	QDir().mkpath(base);

	// Decode off the UI thread (media-info is pure FFmpeg); apply results back on the
	// UI thread with a liveness-checked dispatch so a mid-decode dialog close is safe.
	// std::thread (not QtConcurrent) keeps the plugin free of a new Qt6Concurrent.dll
	// runtime dependency the main app does not otherwise ship.
	QPointer<BackgroundTemplatePicker> self = this;
	importThreadTracker().add(std::thread([self, files, base]() {
		const QList<ImportResult> results = decodeImportBatch(files, base);
		pls_async_call_mt(self, [results](BackgroundTemplatePicker *picker) {
			QString lastId;
			bool anyExceeded = false;
			bool anyUnknownError = false;
			for (const ImportResult &r : results) {
				if (r.status == ImportStatus::Exceeds) {
					anyExceeded = true;
					continue;
				}
				if (r.status != ImportStatus::Ok) {
					anyUnknownError = true;
					continue;
				}

				const QString staticImgPath = !r.staticFramePath.isEmpty() ? r.staticFramePath : ((r.type == 1) ? r.thumbPath : r.file);
				QVariantHash attr;
				attr.insert(QStringLiteral("groupId"), BKG_GROUP_MY);
				attr.insert(QStringLiteral("canDelete"), true);
				attr.insert(QStringLiteral("itemId"), r.itemId);
				attr.insert(QStringLiteral("title"), QFileInfo(r.file).fileName());
				attr.insert(QStringLiteral("type"), r.type);
				attr.insert(QStringLiteral("resourcePath"), r.file);
				attr.insert(QStringLiteral("staticImgPath"), staticImgPath);
				attr.insert(QStringLiteral("thumbnailPath"), r.thumbPath);
				if (BKG_TEMPLATE_CATEGORY->addMyItem(r.itemId, attr)) {
					lastId = r.itemId;
				} else {
					anyUnknownError = true;
				}
			}

			if (const int myTab = picker->indexOfKind(bkg::tab_kind_t::My); myTab >= 0) {
				if (auto *button = picker->m_tabGroup->button(myTab)) {
					button->setChecked(true);
				}
				picker->m_stack->setCurrentIndex(myTab);
				picker->ensureTabButtonVisible(myTab);
			}
			picker->rebuildKind(bkg::tab_kind_t::My);
			if (!lastId.isEmpty()) {
				picker->setSelectedItem(lastId);
				emit picker->itemSelected(BKG_TEMPLATE_CATEGORY->findById(lastId));
			}
			if (anyExceeded) {
				pls_alert_view(picker, moduleText("VirtualBackground.Alert.Title"), moduleText("VirtualBackground.Import.Exceed"),
					       {{QDialogButtonBox::Ok, moduleText("VirtualBackground.OK")}}, QDialogButtonBox::Ok);
			}
			if (anyUnknownError) {
				pls_alert_view(picker, moduleText("VirtualBackground.Alert.Title"), moduleText("VirtualBackground.Import.UnknownError"),
					       {{QDialogButtonBox::Ok, moduleText("VirtualBackground.OK")}}, QDialogButtonBox::Ok);
			}
		});
	}));
}

// A MY item survives losing its cached thumbnail (the media file is what decides validity), but
// its cell would paint empty and a motion item's static frame would stay missing -- so decode the
// media again and rewrite the thumbnail. It goes back to the SAME path recorded in the item's
// custom attr: the whole category is rebuilt from customItems.json on every dialog open, so a new
// path would mean rewriting those attrs.
void BackgroundTemplatePicker::repairMissingThumbnails(const QList<BackgroundTemplateItem> &items)
{
	QList<QPair<QString, QString>> jobs; // media file -> thumbnail path to rewrite
	for (const BackgroundTemplateItem &item : items) {
		if (m_thumbnailRepairAttempted.contains(item.itemId)) {
			continue;
		}
		if (!bkg::needs_thumbnail_repair(QFileInfo(item.filePath).isFile(), QFileInfo(item.thumbnailPath).isFile(), isOwnThumbnailPath(item.thumbnailPath))) {
			continue;
		}
		m_thumbnailRepairAttempted.insert(item.itemId);
		jobs.append({item.filePath, item.thumbnailPath});
	}
	if (jobs.isEmpty()) {
		return;
	}

	// Same threading contract as importFiles(): media-info decoding is pure FFmpeg, and the
	// tracker lets obs_module_unload() join before this DLL is unmapped.
	QPointer<BackgroundTemplatePicker> self = this;
	importThreadTracker().add(std::thread([self, jobs]() {
		bool anyRepaired = false;
		for (const QPair<QString, QString> &job : jobs) {
			QSize size;
			int type = 2;
			const QString suffix = QStringLiteral("_thunmb.png");
			QString staticFramePath;
			if (job.second.endsWith(suffix)) {
				staticFramePath = job.second.left(job.second.size() - suffix.size()) + QStringLiteral("_static.png");
			}
			if (importProbe(job.first, job.second, staticFramePath, &size, &type) == ImportStatus::Ok) {
				anyRepaired = true;
			} else {
				PLS_PLUGIN_WARN("failed to regenerate a missing thumbnail from its media file");
			}
		}
		if (!anyRepaired) {
			return;
		}
		pls_async_call_mt(self, [](BackgroundTemplatePicker *picker) {
			// RECENT can show the same item, so refresh it too.
			picker->rebuildKind(bkg::tab_kind_t::My);
			picker->rebuildKind(bkg::tab_kind_t::Recent);
			picker->applyHighlight();
		});
	}));
}

void bkg_picker_join_import_threads()
{
	importThreadTracker().joinAll();
	// Thumbnail tasks use a bounded Qt pool and must also finish before the plugin DLL is unmapped.
	thumbnailThreadPool().waitForDone();

	// joinAll() only guarantees decodeImportBatch() finished and its pls_async_call_mt()
	// dispatch was posted to this (UI) thread's event queue -- not that Qt has actually run
	// it yet. obs_module_unload() executes on this same thread, so synchronously draining
	// the posted-event queue here processes that dispatch (or drops it if the picker was
	// already destroyed) before returning, instead of leaving it to fire after the plugin
	// DLL -- which owns that queued lambda's code -- has been unmapped.
	QCoreApplication::sendPostedEvents();
}
