/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "bkg-source.hpp"

#include "bkg-compat.hpp"
#include "bkg-catalog.hpp"
#include "bkg-presentation-rules.hpp"
#include "bkg-resource-rules.hpp"
#include "media-info.h"

#include <obs.h>
#include <obs-module.h>
#include <pls-source.h>
#include <libutils-api.h>
#include "source-property-dialog.hpp"

#include <util/dstr.h>
#include <util/platform.h>
#include <util/threading.h>
#include <graphics/image-file.h>

#include <atomic>
#include <cstring>
#include <memory>
#include <string>

#include <QByteArray>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QSaveFile>
#include <QString>
#include <QThreadPool>
#include <QTimer>

#ifdef Q_OS_WIN
#include <Windows.h>
#else
#include <dlfcn.h>
#endif

namespace {
enum class image_type_t { UNKNOWN, MOTION, STATIC };

// Resource type and the media-vs-thumbnail validity rules live in bkg-resource-rules.hpp, free of
// OBS/Qt, so the catalog and the picker apply the same rules this source does.
using bkg::resource_type_t;

// Which child feeds the published texture, and the Hold state that keeps the previous frame on
// screen, live in bkg-presentation-rules.hpp.
using bkg::present_source_t;
using bkg::presentation_inputs_t;

constexpr bool effective_motion_enabled(bool prismResource, bool motionEnabled)
{
	return !prismResource || motionEnabled;
}

bool hasGifExtension(const char *path)
{
	return path && QString::fromUtf8(path).endsWith(QStringLiteral(".gif"), Qt::CaseInsensitive);
}

bool isGifMedia(const char *path)
{
	if (!hasGifExtension(path)) {
		return false;
	}
	QFile file(QString::fromUtf8(path));
	if (!file.open(QIODevice::ReadOnly)) {
		return false;
	}
	const QByteArray header = file.read(6);
	return header == "GIF87a" || header == "GIF89a";
}

QString staticGifFrameCachePath(const char *thumbnailPath)
{
	const QString thumbnail = QString::fromUtf8(thumbnailPath);
	const QFileInfo thumbnailInfo(thumbnail);
	const QString suffix = QStringLiteral("_thunmb.png");
	if (!thumbnailInfo.fileName().endsWith(suffix, Qt::CaseInsensitive) || thumbnailInfo.isSymLink()) {
		return {};
	}

	const QString appDataDir = QDir(pls::rsm::getAppDataPath(QStringLiteral("virtual_bg/"))).canonicalPath();
	const QString parentDir = QFileInfo(thumbnailInfo.absolutePath()).canonicalFilePath();
	if (appDataDir.isEmpty() || parentDir.isEmpty() || parentDir.compare(appDataDir, Qt::CaseInsensitive) != 0) {
		return {};
	}

	const QString cacheName = thumbnailInfo.fileName().left(thumbnailInfo.fileName().size() - suffix.size()) + QStringLiteral("_static.png");
	return QDir(parentDir).filePath(cacheName);
}

bool ensureStaticGifFrameCache(const char *sourcePath, const char *thumbnailPath, QString *cachePath)
{
	const QString source = QString::fromUtf8(sourcePath);
	const QFileInfo sourceInfo(source);
	const QString path = staticGifFrameCachePath(thumbnailPath);
	if (path.isEmpty() || !sourceInfo.isFile() || sourceInfo.isSymLink()) {
		return false;
	}

	const QFileInfo cacheInfo(path);
	if (cacheInfo.isSymLink()) {
		return false;
	}
	if (cacheInfo.isFile() && cacheInfo.lastModified() >= sourceInfo.lastModified()) {
		// QSaveFile writes the cache atomically; a header check avoids decoding its full image.
		QImageReader reader(path, QByteArrayLiteral("png"));
		if (reader.size().isValid()) {
			*cachePath = path;
			return true;
		}
	}

	media_info_t mediaInfo;
	if (!mi_open(&mediaInfo, source.toUtf8().constData(), MI_OPEN_DIRECTLY)) {
		return false;
	}
	auto *frame = static_cast<mi_frame_t *>(mi_get_obj(&mediaInfo, "first_frame_obj"));
	const int width = frame ? frame->width : 0;
	const int height = frame ? frame->height : 0;
	bool saved = false;
	if (frame && frame->data && width > 0 && height > 0) {
		const QImage image(reinterpret_cast<const uchar *>(frame->data), width, height, QImage::Format_RGBA8888);
		QSaveFile output(path);
		if (output.open(QIODevice::WriteOnly) && image.save(&output, "PNG") && output.commit()) {
			saved = true;
		}
	}
	mi_free(&mediaInfo);
	if (!saved) {
		return false;
	}

	*cachePath = path;
	return true;
}

static_assert(effective_motion_enabled(true, true));
static_assert(!effective_motion_enabled(true, false));
static_assert(effective_motion_enabled(false, true));
static_assert(effective_motion_enabled(false, false));

struct LocalImagePollState;

struct background_template_source {
	obs_source_t *source = nullptr;

	resource_type_t resource_type = resource_type_t::RT_Unknown;

	char *file_path = nullptr;
	char *image_file_path = nullptr;
	char *thumbnail_file_path = nullptr;
	mutable QByteArray gif_static_frame_path;

	bool is_motion_image = false;
	bool image_is_gif = false;
	bool motion_enabled = true;

	bool image_active = false;
	bool video_active = false;
	// Whether the parent bkg source itself is active (obs_source_activate/deactivate),
	// e.g. shown on the current scene; guarded by src_mutex like the other cross-thread
	// flags. A hidden source can still be shown explicitly by its properties dialog below.
	bool parent_active = false;
	// A properties dialog holds a showing ref without activating the source. Keep its preview
	// rendering while that ref exists, even when the source is hidden from the scene.
	bool parent_showing = false;

	obs_source_t *image = nullptr;
	obs_source_t *video = nullptr;

	gs_texture_t *source_texture = nullptr;
	gs_texture_t *candidate_texture = nullptr;
	bool source_texture_is_image = false;
	uint64_t image_content_revision = 0;
	uint64_t source_texture_image_revision = 0;
	// Do not present a held frame after its resource changed while the source was hidden.
	bool source_texture_invalidated = false;

	bool source_texture_clear = false;
	bool first_video_frame_ready = false;
	bool render_video = false;
	uint64_t source_texture_generation = 0;
	std::shared_ptr<LocalImagePollState> local_image_poll;
	// Last media-error state observed by video_tick, cached under src_mutex so activate()/
	// deactivate() can re-derive the presented source without reaching into the child.
	bool video_error = false;
	// Also committed under src_mutex, together with video_error: latching it from a query taken
	// before the generation re-check would let an outgoing video's error suppress the warning
	// for whatever replaced it.
	bool media_error_logged = false;
	bool render_target_error_logged = false;
	bool update_in_progress = false;
	bool video_source_current = false;
	uint64_t resource_generation = 0;

	pthread_mutex_t src_mutex;
	uint32_t src_width = 0;
	uint32_t src_height = 0;

	// Caller must already hold src_mutex. Kept separate from set_source_active() below so
	// refresh_child_active_locked() can flip both children under one lock acquisition
	// instead of deadlocking on src_mutex by calling the locking wrapper recursively.
	void set_source_active_locked(obs_source_t *source_, bool &source_active, bool active)
	{
		if (source_active != active) {
			source_active = active;
			if (active) {
				obs_source_inc_active(source_);
			} else {
				obs_source_dec_active(source_);
			}
		}
	}

	void set_source_active(obs_source_t *source_, bool &source_active, bool active)
	{
		pthread_mutex_lock(&src_mutex);
		set_source_active_locked(source_, source_active, active);
		pthread_mutex_unlock(&src_mutex);
	}

	void set_image_active(bool active) { set_source_active(image, this->image_active, active); }

	void set_video_active(bool active) { set_source_active(video, this->video_active, active); }

	// Caller must already hold src_mutex. Snapshot of everything decide_present_source() needs,
	// taken from the CURRENT field values so the decision cannot straddle a concurrent change.
	presentation_inputs_t presentation_inputs_locked() const
	{
		presentation_inputs_t inputs;
		inputs.type = resource_type;
		inputs.motionEnabled = motion_enabled;
		inputs.videoSourceCurrent = video_source_current;
		inputs.renderVideoGate = render_video;
		inputs.videoError = video_error;
		inputs.hasHeldFrame = source_texture != nullptr && !source_texture_invalidated;
		return inputs;
	}

	// Caller must already hold src_mutex. Recomputes which child (image/video) should be
	// active from the CURRENT parent visibility/resource_type/motion_enabled/render_video/
	// first_video_frame_ready and commits it via set_source_active_locked(), all inside the
	// same critical section as whatever just changed one of those fields (activate/
	// activate/deactivate/show/hide changing parent visibility, update() changing resource_type,
	// or video_tick setting first_video_frame_ready). Do not compute this from values
	// snapshotted earlier and then
	// applied after unlocking -- that reintroduces the TOCTOU this exists to close: another
	// thread's activate/deactivate could run in the gap and have its own commit immediately
	// undone by this call acting on stale data.
	void refresh_child_active_locked()
	{
		const bool parentVisible = parent_active || parent_showing;
		// The video child cannot follow the presented source: it has to be active to reach
		// the first frame that later opens the render gate. So it stays keyed on
		// first_video_frame_ready, exactly as before.
		const bool wantVideo = parentVisible && resource_type == resource_type_t::RT_Video && motion_enabled && video_source_current && first_video_frame_ready;

		// The image child is activated only while it is the presented source, so the Hold
		// window neither activates nor renders it. "&& !wantVideo" keeps the
		// children mutually exclusive on the one tick where the first frame is ready but the
		// render gate has not caught up yet: the decision can still say Image there (first
		// selection with nothing to hold, or a late error), and without the guard both
		// children would be activated at once. Presenting the image unactivated for that
		// tick is fine -- image_source renders regardless of its active state.
		const present_source_t present = parentVisible ? bkg::decide_present_source(presentation_inputs_locked()) : present_source_t::Clear;
		set_source_active_locked(image, image_active, present == present_source_t::Image && !wantVideo);
		set_source_active_locked(video, video_active, wantVideo);
	}

	bool resource_is_image() const
	{
		switch (resource_type) {
		case resource_type_t::RT_Image:
			return true;
		case resource_type_t::RT_Video:
			return !motion_enabled;
		default:
			return false;
		}
	}

	auto exists_predicate() const
	{
		return [this](const char *path) { return is_file_exists(path); };
	}

	const char *get_image_file_path() const
	{
		const char *path = bkg::image_path_to_use(resource_type, is_motion_image, motion_enabled, resource_paths(), exists_predicate());
		if (!hasGifExtension(path)) {
			return path;
		}
		QString cachePath;
		if (ensureStaticGifFrameCache(path, thumbnail_file_path, &cachePath)) {
			gif_static_frame_path = cachePath.toUtf8();
			return gif_static_frame_path.constData();
		}
		// Keep malformed GIF-shaped paths out of OBS's image decoder. If decoding fails,
		// retain the existing thumbnail fallback so saved projects remain usable.
		if (hasGifExtension(thumbnail_file_path) || !is_file_exists(thumbnail_file_path)) {
			PLS_PLUGIN_WARN("background template GIF has no usable static frame cache");
			return nullptr;
		}
		return thumbnail_file_path;
	}

	bool resource_is_video() const
	{
		switch (resource_type) {
		case resource_type_t::RT_Image:
			return false;
		case resource_type_t::RT_Video:
			return motion_enabled;
		default:
			return false;
		}
	}

	const char *get_video_file_path() const { return bkg::video_path_to_use(resource_type, motion_enabled, resource_paths(), exists_predicate()); }

	obs_source_t *get_video_ref()
	{
		pthread_mutex_lock(&src_mutex);
		obs_source_t *video_ref = resource_is_video() && video_source_current ? obs_source_get_ref(video) : nullptr;
		pthread_mutex_unlock(&src_mutex);
		return video_ref;
	}

	void sync_video_playback_state()
	{
		for (;;) {
			pthread_mutex_lock(&src_mutex);
			const bool shouldPlay = parent_active || parent_showing;
			obs_source_t *video_ref = resource_is_video() && video_source_current ? obs_source_get_ref(video) : nullptr;
			pthread_mutex_unlock(&src_mutex);

			if (!video_ref) {
				return;
			}

			obs_source_media_play_pause(video_ref, !shouldPlay);

			pthread_mutex_lock(&src_mutex);
			const bool state_is_current = video == video_ref && resource_is_video() && video_source_current && (parent_active || parent_showing) == shouldPlay;
			pthread_mutex_unlock(&src_mutex);
			obs_source_release(video_ref);

			if (state_is_current) {
				return;
			}
		}
	}

	void update_source_file_path(bool force_update_image, bool force_update_video)
	{
		if (!force_update_image) {
			obs_data_t *old_image_settings = obs_source_get_settings(image);
			bool image_settings_changed = is_changed(obs_data_get_string(old_image_settings, "file"), get_image_file_path()) ||
						      is_changed(obs_data_get_string(old_image_settings, "thumbnail_file"), thumbnail_file_path);
			obs_data_release(old_image_settings);

			if (image_settings_changed) {
				update_image_source_file_path();
			}

		} else {
			update_image_source_file_path();
		}

		if (!force_update_video) {
			obs_data_t *old_video_settings = obs_source_get_settings(video);
			bool video_settings_changed = is_changed(obs_data_get_string(old_video_settings, "local_file"), get_video_file_path()) ||
						      is_changed(obs_data_get_string(old_video_settings, "thumbnail_file"), thumbnail_file_path);
			obs_data_release(old_video_settings);

			if (video_settings_changed) {
				update_video_source_file_path();
			}
		} else {
			update_video_source_file_path();
		}
	}

	void update_image_source_file_path()
	{
		obs_data_t *image_settings = obs_data_create();
		obs_data_set_string(image_settings, "file", get_image_file_path());
		obs_data_set_string(image_settings, "thumbnail_file", thumbnail_file_path);
		obs_source_update(image, image_settings);
		obs_data_release(image_settings);
	}

	obs_source_t *create_video_source() const
	{
		obs_data_t *video_settings = obs_data_create();
		obs_data_set_bool(video_settings, "is_local_file", true);
		obs_data_set_bool(video_settings, "bgm_source", false);
		obs_data_set_bool(video_settings, "looping", true);
		obs_data_set_bool(video_settings, "hw_decode", false);
		obs_data_set_bool(video_settings, "virtual_background_source", true);
		obs_data_set_string(video_settings, "local_file", get_video_file_path());
		obs_data_set_string(video_settings, "thumbnail_file", thumbnail_file_path);
		obs_data_set_bool(video_settings, "restart_on_activate", false);

		obs_source_t *new_video = obs_source_create_private("ffmpeg_source", nullptr, video_settings);
		obs_data_release(video_settings);
		if (new_video) {
			// The FFmpeg source starts during create when restart_on_activate is false.
			// Keep hidden backgrounds from decoding until their parent is active.
			obs_source_media_play_pause(new_video, true);
		}
		return new_video;
	}

	void update_video_source_file_path()
	{
		obs_source_t *new_video = create_video_source();
		if (!new_video) {
			pthread_mutex_lock(&src_mutex);
			video_source_current = false;
			first_video_frame_ready = false;
			render_video = false;
			video_error = false;
			refresh_child_active_locked();
			pthread_mutex_unlock(&src_mutex);
			PLS_PLUGIN_ERROR("Failed to replace virtual background video source.");
			return;
		}

		pthread_mutex_lock(&src_mutex);
		obs_source_t *old_video = video;
		if (video_active) {
			obs_source_dec_active(old_video);
			video_active = false;
		}
		video = new_video;
		video_source_current = true;
		first_video_frame_ready = false;
		render_video = false;
		// The replacement source has not reported anything yet; carrying the old source's
		// error over would send the very first tick straight to the static-frame fallback.
		video_error = false;
		pthread_mutex_unlock(&src_mutex);
		sync_video_playback_state();

		obs_source_release(old_video);
	}

	bool is_changed(const char *file_path_, const char *new_file_path) const
	{
		if (file_path_ == new_file_path) {
			return false;
		} else if (!file_path_ || !new_file_path) {
			return true;
		} else if (strcmp(file_path_, new_file_path)) {
			return true;
		}
		return false;
	}

	bkg::resource_paths_t resource_paths() const { return {file_path, image_file_path}; }

	bool is_file_exists(const char *file_path_) const
	{
		if (!file_path_ || !file_path_[0]) {
			return false;
		}

		QFile file(QString::fromUtf8(file_path_));
		return file.exists();
	}
};

inline bool is_empty(const char *str)
{
	return !str || !str[0];
}

inline bool is_not_empty(const char *str)
{
	return !is_empty(str);
}

char *dup_cstr(const std::string &value)
{
	if (value.empty()) {
		return nullptr;
	}
#if defined(Q_OS_WIN)
	return _strdup(value.c_str());
#else
	return strdup(value.c_str());
#endif
}

void background_template_source_init(background_template_source *context, obs_data_t *settings)
{
	auto image_type = static_cast<image_type_t>(obs_data_get_int(settings, "item_type"));
	const char *file_path_origin = obs_data_get_string(settings, "file_path");
	const bool gifMedia = image_type == image_type_t::STATIC && isGifMedia(file_path_origin);
	context->is_motion_image = image_type == image_type_t::MOTION;

	// resource_type/motion_enabled are read from video_tick() on the video thread;
	// lock the write so that reader observes a consistent pair, not a torn update.
	pthread_mutex_lock(&context->src_mutex);
	context->motion_enabled = effective_motion_enabled(obs_data_get_bool(settings, "prism_resource"), obs_data_get_bool(settings, "motion_enabled"));

	switch (image_type) {
	case image_type_t::MOTION:
		context->resource_type = resource_type_t::RT_Video;
		break;
	case image_type_t::STATIC:
		context->resource_type = gifMedia ? resource_type_t::RT_Video : resource_type_t::RT_Image;
		break;
	default:
		context->resource_type = resource_type_t::RT_Unknown;
		break;
	}
	pthread_mutex_unlock(&context->src_mutex);

	if (context->is_changed(context->file_path, file_path_origin)) {
		if (context->file_path) {
			pls_free(context->file_path);
		}
		context->file_path = is_not_empty(file_path_origin) ? dup_cstr(file_path_origin) : nullptr;
	}

	const char *image_file_path_origin = obs_data_get_string(settings, "image_file_path");
	if (context->is_changed(context->image_file_path, image_file_path_origin)) {
		if (context->image_file_path) {
			pls_free(context->image_file_path);
		}
		context->image_file_path = is_not_empty(image_file_path_origin) ? dup_cstr(image_file_path_origin) : nullptr;
	}

	const char *thumbnail_file_path_origin = obs_data_get_string(settings, "thumbnail_file_path");
	if (context->is_changed(context->thumbnail_file_path, thumbnail_file_path_origin)) {
		if (context->thumbnail_file_path) {
			pls_free(context->thumbnail_file_path);
		}
		context->thumbnail_file_path = is_not_empty(thumbnail_file_path_origin) ? dup_cstr(thumbnail_file_path_origin) : nullptr;
	}
	const char *imagePath = context->get_image_file_path();
	pthread_mutex_lock(&context->src_mutex);
	context->image_is_gif = imagePath && QString::fromUtf8(imagePath).endsWith(".gif", Qt::CaseInsensitive);
	pthread_mutex_unlock(&context->src_mutex);
}

QString local_static_image_file(obs_source_t *source)
{
	obs_data_t *settings = obs_source_get_settings(source);
	if (!settings) {
		return {};
	}
	const char *filePath = obs_data_get_string(settings, "file_path");
	const bool localStatic = static_cast<image_type_t>(obs_data_get_int(settings, "item_type")) == image_type_t::STATIC && !obs_data_get_bool(settings, "prism_resource");
	const QString path = localStatic && filePath ? QString::fromUtf8(filePath) : QString();
	obs_data_release(settings);
	return path;
}

struct LocalImagePollState {
	std::unique_ptr<obs_weak_source_t, decltype(&obs_weak_source_release)> weak{nullptr, obs_weak_source_release};
	background_template_source *context = nullptr;
	QString path;
	QDateTime modified;
	qint64 size = -1;
	bool hasMetadata = false;
	bool firstShowNeedsReload = true;
	QTimer *timer = nullptr; // UI thread only
	std::atomic<uint64_t> generation{0};
	uint64_t nextRequestId = 0;
	uint64_t activeRequestId = 0;
	uint8_t outstandingRequests = 0;
	std::atomic_bool cancelled{false};
};

void stop_local_image_poll_ui(const std::shared_ptr<LocalImagePollState> &state, bool destroyTimer)
{
	// Results already queued by the worker must not apply after hide, switch or destruction.
	++state->generation;
	state->activeRequestId = 0;
	if (state->timer) {
		state->timer->stop();
		if (destroyTimer) {
			state->timer->deleteLater();
			state->timer = nullptr;
		}
	}
}

void refresh_local_image_poll_ui(const std::shared_ptr<LocalImagePollState> &state, bool pollNow);

bool retain_local_image_metadata_module()
{
	static const bool retained = [] {
#ifdef Q_OS_WIN
		HMODULE module = nullptr;
		return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&retain_local_image_metadata_module), &module) != 0;
#else
		Dl_info info{};
		if (!dladdr(reinterpret_cast<const void *>(&retain_local_image_metadata_module), &info) || !info.dli_fname)
			return false;
		return dlopen(info.dli_fname, RTLD_NOW | RTLD_LOCAL) != nullptr;
#endif
	}();
	return retained;
}

QThreadPool &local_image_metadata_pool()
{
	// An in-flight filesystem query may never return. Keep its pool alive until
	// process exit, after retaining this module's worker code for the same span.
	static QThreadPool *pool = [] {
		auto *instance = new QThreadPool;
		instance->setMaxThreadCount(2);
		return instance;
	}();
	return *pool;
}

std::atomic_bool &local_image_metadata_stopping()
{
	static std::atomic_bool stopping{false};
	return stopping;
}

void request_local_image_metadata(const std::shared_ptr<LocalImagePollState> &state)
{
	if (local_image_metadata_stopping() || state->cancelled || state->activeRequestId || state->outstandingRequests >= 2) {
		return;
	}
	if (!retain_local_image_metadata_module()) {
		static std::atomic_bool logged{false};
		if (!logged.exchange(true))
			PLS_PLUGIN_WARN("Failed to retain local background image metadata worker module.");
		return;
	}
	const QString path = state->path;
	const uint64_t generation = state->generation;
	const uint64_t requestId = ++state->nextRequestId;
	state->activeRequestId = requestId;
	++state->outstandingRequests;
	local_image_metadata_pool().start([state, path, generation, requestId]() {
		if (local_image_metadata_stopping() || state->cancelled || state->generation != generation) {
			if (!local_image_metadata_stopping() && !state->cancelled) {
				pls_async_call_mt([state, requestId]() {
					if (local_image_metadata_stopping())
						return;
					--state->outstandingRequests;
					if (state->activeRequestId == requestId) {
						state->activeRequestId = 0;
					}
					refresh_local_image_poll_ui(state, true);
				});
			}
			return;
		}
		const QFileInfo info(path);
		const QDateTime modified = info.lastModified();
		const qint64 size = info.isFile() ? info.size() : -1;
		if (local_image_metadata_stopping() || state->cancelled) {
			return;
		}
		pls_async_call_mt([state, path, generation, requestId, modified, size]() {
			if (local_image_metadata_stopping())
				return;
			--state->outstandingRequests;
			if (state->cancelled) {
				return;
			}
			if (state->activeRequestId != requestId) {
				refresh_local_image_poll_ui(state, true);
				return;
			}
			state->activeRequestId = 0;
			refresh_local_image_poll_ui(state, false);
			if (state->cancelled || state->generation != generation || state->path != path || !state->timer || !state->timer->isActive()) {
				if (!state->cancelled && state->timer && state->timer->isActive()) {
					request_local_image_metadata(state);
				}
				return;
			}
			if (!state->hasMetadata) {
				state->modified = modified;
				state->size = size;
				state->hasMetadata = true;
			} else if (modified != state->modified || size != state->size) {
				state->modified = modified;
				state->size = size;
				const auto source = std::unique_ptr<obs_source_t, decltype(&obs_source_release)>(obs_weak_source_get_source(state->weak.get()), obs_source_release);
				if (source) {
					// The child's source_update signal invalidates the cache after the reload completes.
					obs_source_update(state->context->image, nullptr);
				}
			}
		});
	});
}

void refresh_local_image_poll_ui(const std::shared_ptr<LocalImagePollState> &state, bool pollNow)
{
	if (state->cancelled || local_image_metadata_stopping()) {
		stop_local_image_poll_ui(state, true);
		return;
	}
	const auto source = std::unique_ptr<obs_source_t, decltype(&obs_source_release)>(obs_weak_source_get_source(state->weak.get()), obs_source_release);
	if (!source) {
		stop_local_image_poll_ui(state, true);
		return;
	}
	auto *context = state->context;
	pthread_mutex_lock(&context->src_mutex);
	const bool visibleImage = context->image_active && (context->parent_active || context->parent_showing) && !context->update_in_progress && context->resource_type == resource_type_t::RT_Image;
	pthread_mutex_unlock(&context->src_mutex);
	const QString path = visibleImage ? local_static_image_file(source.get()) : QString();
	if (path.isEmpty()) {
		if ((state->timer && state->timer->isActive()) || state->activeRequestId) {
			stop_local_image_poll_ui(state, false);
		}
		return;
	}
	const bool pathChanged = path != state->path;
	if (pathChanged) {
		// A newly selected image is loaded by the normal source update; establish its baseline here.
		state->path = path;
		state->hasMetadata = false;
		++state->generation;
		state->activeRequestId = 0;
	}
	if (!state->timer) {
		state->timer = new QTimer(QCoreApplication::instance());
		QObject::connect(state->timer, &QTimer::timeout, state->timer, [state]() { refresh_local_image_poll_ui(state, true); });
	}
	const bool wasActive = state->timer->isActive();
	if (!wasActive) {
		state->timer->start(1000);
	}
	if (state->firstShowNeedsReload) {
		// The file may have changed between source creation and its first show.
		state->firstShowNeedsReload = false;
		obs_source_update(context->image, nullptr);
	}
	// Check immediately after show/activate so edits made while hidden are not missed.
	if (pathChanged || !wasActive || pollNow) {
		request_local_image_metadata(state);
	}
}

void refresh_local_image_poll(background_template_source *context)
{
	const auto state = context->local_image_poll;
	if (state && !state->cancelled) {
		pls_async_call_mt([state]() { refresh_local_image_poll_ui(state, false); });
	}
}

void start_local_image_poll(background_template_source *context)
{
	auto state = std::make_shared<LocalImagePollState>();
	state->weak.reset(obs_source_get_weak_source(context->source));
	if (!state->weak) {
		PLS_PLUGIN_WARN("Failed to observe local background template image source.");
		return;
	}
	state->context = context;
	context->local_image_poll = state;
	refresh_local_image_poll(context);
}

const char *background_template_source_get_name(void *param)
{
	pls_unused(param);
	return obs_module_text("VirtualBackground.SourceName");
}

bool select_background_clicked(obs_properties_t *props, obs_property_t *property, void *data)
{
	pls_unused(props, property);
	auto context = static_cast<background_template_source *>(data);
	if (!context) {
		return false;
	}

	// get_ref (not the raw context->source pointer) so the source cannot be freed
	// between this click and the deferred UI-thread dispatch below.
	obs_source_t *src = obs_source_get_ref(context->source);
	if (!src) {
		return false;
	}
	pls_async_call_mt([src]() {
		PLSSourcePropertyDialog::openForSource(src);
		obs_source_release(src);
	});
	return false;
}

obs_properties_t *background_template_source_properties(void *data)
{
	obs_properties_t *props = obs_properties_create();
	obs_properties_add_button2(props, "select_background", obs_module_text("VirtualBackground.SelectButton"), select_background_clicked, data);
	return props;
}

void image_source_updated(void *data, calldata_t *)
{
	auto *context = static_cast<background_template_source *>(data);
	pthread_mutex_lock(&context->src_mutex);
	// This signal fires after the image source applies its deferred settings and reloads.
	++context->image_content_revision;
	pthread_mutex_unlock(&context->src_mutex);
}

bool init_image_source(background_template_source *context)
{
	if (!context) {
		return false;
	}
	if (context->image) {
		return true;
	}

	obs_data_t *image_settings = obs_data_create();
	obs_data_set_string(image_settings, "file", context->get_image_file_path());
	context->image = obs_source_create_private("image_source", "prism_virtual_background_image_source", image_settings);
	obs_data_release(image_settings);
	if (context->image) {
		signal_handler_connect(obs_source_get_signal_handler(context->image), "update", image_source_updated, context);
	}
	return context->image != nullptr;
}

bool init_video_source(background_template_source *context)
{
	if (!context) {
		return false;
	}
	if (context->video) {
		return true;
	}

	context->video = context->create_video_source();
	context->video_source_current = context->video != nullptr;
	return context->video != nullptr;
}

void background_template_source_update(void *data, obs_data_t *settings)
{
	auto context = static_cast<background_template_source *>(data);

	bool path_is_changed = false;
	bool force_auto_restore = obs_data_get_bool(settings, "force_auto_restore");
	const auto imageType = static_cast<image_type_t>(obs_data_get_int(settings, "item_type"));
	const bool motionEnabled = effective_motion_enabled(obs_data_get_bool(settings, "prism_resource"), obs_data_get_bool(settings, "motion_enabled"));
	const bool gifMedia = imageType == image_type_t::STATIC && isGifMedia(obs_data_get_string(settings, "file_path"));
	pthread_mutex_lock(&context->src_mutex);
	const bool retryVideoSource = (imageType == image_type_t::MOTION || gifMedia) && motionEnabled && !context->video_source_current;
	pthread_mutex_unlock(&context->src_mutex);
	if (!force_auto_restore) {
		path_is_changed = context->is_changed(context->file_path, obs_data_get_string(settings, "file_path")) ||
				  context->is_changed(context->image_file_path, obs_data_get_string(settings, "image_file_path")) ||
				  context->is_changed(context->thumbnail_file_path, obs_data_get_string(settings, "thumbnail_file_path"));
		if (!(path_is_changed || context->motion_enabled != motionEnabled || retryVideoSource)) {
			return;
		}
	} else {
		obs_data_set_bool(settings, "force_auto_restore", false);
	}

	pthread_mutex_lock(&context->src_mutex);
	const bool parentInactiveAtUpdateStart = !context->parent_active;
	context->update_in_progress = true;
	context->resource_generation++;
	pthread_mutex_unlock(&context->src_mutex);

	background_template_source_init(context, settings);
	context->update_source_file_path(force_auto_restore, force_auto_restore || retryVideoSource);

	// resource_type/motion_enabled/parent visibility read, active-state decision, and commit
	// all happen under one lock acquisition (refresh_child_active_locked), so a concurrent
	// activate()/deactivate()/show()/hide() changing parent visibility can't land in the gap
	// between an
	// earlier read and a later set_*_active() call and get undone by a stale decision here.
	pthread_mutex_lock(&context->src_mutex);
	context->source_texture_clear = context->resource_type == resource_type_t::RT_Unknown;
	context->source_texture_invalidated = context->source_texture_invalidated || parentInactiveAtUpdateStart || !context->parent_active;
	context->update_in_progress = false;
	context->resource_generation++;
	context->refresh_child_active_locked();
	pthread_mutex_unlock(&context->src_mutex);
	refresh_local_image_poll(context);
}

void background_template_source_defaults(obs_data_t *settings)
{
	obs_data_set_default_bool(settings, "force_auto_restore", false);
	obs_data_set_default_string(settings, "item_id", "");
	obs_data_set_default_int(settings, "item_type", 0);
	obs_data_set_default_bool(settings, "prism_resource", false);
	obs_data_set_default_bool(settings, "motion_enabled", true);
	obs_data_set_default_string(settings, "file_path", "");
	obs_data_set_default_string(settings, "image_file_path", "");
	obs_data_set_default_string(settings, "thumbnail_file_path", "");
}

void background_template_source_destroy(void *data);

void *background_template_source_create(obs_data_t *settings, obs_source_t *source)
{
	if (BKG_TEMPLATE_CATEGORY->isJsonLoaded()) {
		const QString itemId = QString::fromUtf8(obs_data_get_string(settings, "item_id"));
		if (!itemId.isEmpty()) {
			const auto item = BKG_TEMPLATE_CATEGORY->findById(itemId);
			const bool resourceMissing = item.itemId.isEmpty() || !QFileInfo(item.filePath).isFile() ||
					(item.isMotion() && !QFileInfo(item.imageFilePath).isFile());
			if (resourceMissing) {
				obs_data_set_string(settings, "item_id", "");
				obs_data_set_int(settings, "item_type", 0);
				obs_data_set_bool(settings, "prism_resource", false);
				obs_data_set_bool(settings, "motion_enabled", true);
				obs_data_set_string(settings, "file_path", "");
				obs_data_set_string(settings, "image_file_path", "");
				obs_data_set_string(settings, "thumbnail_file_path", "");
			} else if (obs_data_get_int(settings, "item_type") != item.itemType ||
					obs_data_get_bool(settings, "prism_resource") != item.isRemote() ||
					QString::fromUtf8(obs_data_get_string(settings, "file_path")) != item.filePath ||
					QString::fromUtf8(obs_data_get_string(settings, "image_file_path")) != item.imageFilePath ||
					QString::fromUtf8(obs_data_get_string(settings, "thumbnail_file_path")) != item.thumbnailPath) {
				obs_data_set_int(settings, "item_type", item.itemType);
				obs_data_set_bool(settings, "prism_resource", item.isRemote());
				obs_data_set_string(settings, "file_path", item.filePath.toUtf8().constData());
				obs_data_set_string(settings, "image_file_path", item.imageFilePath.toUtf8().constData());
				obs_data_set_string(settings, "thumbnail_file_path", item.thumbnailPath.toUtf8().constData());
			}
		}
	}

	auto context = pls_new_nothrow<background_template_source>();
	if (!context) {
		PLS_PLUGIN_ERROR("virtual background create failed, because out of memory.");
		return nullptr;
	}

	context->source = source;

	// Must exist before background_template_source_init() below, which locks it
	// to guard resource_type/motion_enabled against a concurrent video_tick read.
	pthread_mutex_init_value(&context->src_mutex);
	if (pthread_mutex_init(&context->src_mutex, nullptr) != 0) {
		PLS_PLUGIN_ERROR("Init source mutex failed.");
		pls_delete(context);
		return nullptr;
	}

	background_template_source_init(context, settings);

	if (!init_image_source(context) || !init_video_source(context)) {
		PLS_PLUGIN_ERROR("virtual background create failed, because sub-source creation failed.");
		background_template_source_destroy(context);
		return nullptr;
	}
	start_local_image_poll(context);

	if (proc_handler_t *handler = obs_source_get_proc_handler(source)) {
		proc_handler_add(
			handler, "void open_prism_properties()", [](void *data, calldata_t *) { PLSSourcePropertyDialog::openForSource(static_cast<background_template_source *>(data)->source); },
			context);
	}

	return context;
}

void background_template_source_destroy(void *data)
{
	auto context = static_cast<background_template_source *>(data);
	if (auto state = std::move(context->local_image_poll)) {
		state->cancelled = true;
		pls_async_call_mt([state]() { stop_local_image_poll_ui(state, true); });
	}

	if (context->file_path) {
		pls_free(context->file_path);
	}

	if (context->image_file_path) {
		pls_free(context->image_file_path);
	}

	if (context->thumbnail_file_path) {
		pls_free(context->thumbnail_file_path);
	}

	if (context->image) {
		signal_handler_disconnect(obs_source_get_signal_handler(context->image), "update", image_source_updated, context);
		context->set_image_active(false);
		obs_source_release(context->image);
	}

	if (context->video) {
		context->set_video_active(false);
		obs_source_release(context->video);
	}

	if (context->source_texture) {
		obs_enter_graphics();
		gs_texture_destroy(context->source_texture);
		obs_leave_graphics();
	}
	if (context->candidate_texture) {
		obs_enter_graphics();
		gs_texture_destroy(context->candidate_texture);
		obs_leave_graphics();
	}

	pthread_mutex_destroy(&context->src_mutex);

	pls_delete(context);
}

uint32_t background_template_source_get_width(void *data)
{
	auto context = static_cast<background_template_source *>(data);

	pthread_mutex_lock(&context->src_mutex);
	uint32_t width = context->src_width;
	pthread_mutex_unlock(&context->src_mutex);

	return width;
}

uint32_t background_template_source_get_height(void *data)
{
	auto context = static_cast<background_template_source *>(data);

	pthread_mutex_lock(&context->src_mutex);
	uint32_t height = context->src_height;
	pthread_mutex_unlock(&context->src_mutex);
	return height;
}

void background_template_source_video_render(void *data, gs_effect_t *effect)
{
	auto context = static_cast<background_template_source *>(data);
	pthread_mutex_lock(&context->src_mutex);
	const bool sourceTextureInvalidated = context->source_texture_invalidated;
	pthread_mutex_unlock(&context->src_mutex);
	if (sourceTextureInvalidated) {
		return;
	}

	// source_texture stays null until render() has selected a valid item (see its
	// source_width/height <= 0 early-out above); this callback fires every frame regardless
	// of selection state, so without this guard gs_draw_sprite(nullptr, 0, 0, 0) below spams
	// "A sprite cannot be drawn without a width/height" for as long as nothing is selected.
	if (!context->source_texture) {
		return;
	}
	const bool srgb = gs_get_color_space() == GS_CS_SRGB;
	const bool previous = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(!srgb);

	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);

	gs_eparam_t *const param = gs_effect_get_param_by_name(effect, "image");
	if (srgb) {
		gs_effect_set_texture(param, context->source_texture);
	} else {
		gs_effect_set_texture_srgb(param, context->source_texture);
	}

	gs_draw_sprite(context->source_texture, 0, 0, 0);

	gs_blend_state_pop();
	gs_enable_framebuffer_srgb(previous);
}

bool background_template_source_render_to_texture(background_template_source *bg_source, obs_source_t *source, gs_texture_t *&texture, uint32_t &sourceWidth, uint32_t &sourceHeight)
{
	if (!source) {
		return false;
	}

	sourceWidth = obs_source_get_width(source);
	sourceHeight = obs_source_get_height(source);
	// The child has nothing to draw yet. Refusing to render (rather than rendering an empty
	// frame) is what leaves the previously published texture untouched on screen.
	if (sourceWidth == 0 || sourceHeight == 0) {
		return false;
	}

	obs_enter_graphics();
	if (texture) {
		uint32_t tex_width = gs_texture_get_width(texture);
		uint32_t tex_height = gs_texture_get_height(texture);
		if (tex_width != sourceWidth || tex_height != sourceHeight) {
			gs_texture_destroy(texture);
			texture = nullptr;
		}
	}

	if (!texture) {
		texture = gs_texture_create(sourceWidth, sourceHeight, GS_RGBA, 1, nullptr, GS_RENDER_TARGET);
	}

	if (!texture) {
		obs_leave_graphics();
		if (!bg_source->render_target_error_logged) {
			bg_source->render_target_error_logged = true;
			PLS_PLUGIN_ERROR("Failed to create virtual background render target.");
		}
		return false;
	}
	bg_source->render_target_error_logged = false;

	gs_texture_t *pre_rt = gs_get_render_target();
	gs_projection_push();
	gs_viewport_push();
	gs_matrix_push();
	gs_matrix_identity();

	gs_set_render_target(texture, nullptr);
	gs_set_viewport(0, 0, sourceWidth, sourceHeight);
	struct vec4 clear_color = {};
	vec4_zero(&clear_color);
	gs_clear(GS_CLEAR_COLOR, &clear_color, 1.0f, 0);

	gs_ortho(0.0f, float(sourceWidth), 0.0f, float(sourceHeight), -100.0f, 100.0f);
	obs_source_video_render(source);

	gs_set_render_target(pre_rt, nullptr);
	gs_matrix_pop();
	gs_viewport_pop();
	gs_projection_pop();

	obs_leave_graphics();
	return true;
}

void background_template_source_render(void *data, obs_source_t *source, uint64_t resourceGeneration, bool staticFrame)
{
	auto bg_source = static_cast<background_template_source *>(data);
	uint64_t imageRevision = 0;
	if (staticFrame) {
		const uint32_t sourceWidth = obs_source_get_width(source);
		const uint32_t sourceHeight = obs_source_get_height(source);
		pthread_mutex_lock(&bg_source->src_mutex);
		imageRevision = bg_source->image_content_revision;
		const bool frameUnchanged = !bg_source->update_in_progress && !bg_source->source_texture_invalidated && bg_source->source_texture && !bg_source->image_is_gif &&
					    bg_source->source_texture_is_image && bg_source->resource_generation == resourceGeneration && bg_source->source_texture_generation == resourceGeneration &&
					    bg_source->src_width == sourceWidth && bg_source->src_height == sourceHeight && bg_source->source_texture_image_revision == imageRevision;
		pthread_mutex_unlock(&bg_source->src_mutex);
		if (frameUnchanged) {
			return;
		}
	}

	uint32_t sourceWidth = 0;
	uint32_t sourceHeight = 0;
	if (!background_template_source_render_to_texture(bg_source, source, bg_source->candidate_texture, sourceWidth, sourceHeight)) {
		return;
	}

	pthread_mutex_lock(&bg_source->src_mutex);
	if (!bg_source->update_in_progress && bg_source->resource_generation == resourceGeneration) {
		gs_texture_t *previousTexture = bg_source->source_texture;
		bg_source->source_texture = bg_source->candidate_texture;
		bg_source->candidate_texture = previousTexture;
		bg_source->src_width = sourceWidth;
		bg_source->src_height = sourceHeight;
		bg_source->source_texture_generation = resourceGeneration;
		bg_source->source_texture_is_image = staticFrame;
		if (staticFrame) {
			bg_source->source_texture_image_revision = imageRevision;
		}
		bg_source->source_texture_invalidated = false;
	}
	pthread_mutex_unlock(&bg_source->src_mutex);
}

void background_template_source_video_tick(void *data, float)
{
	auto context = static_cast<background_template_source *>(data);
	gs_texture_t *invalidatedSourceTexture = nullptr;
	gs_texture_t *invalidatedCandidateTexture = nullptr;

	// Take the video ref and the generation stamp under the lock, so the child cannot be swapped
	// out from under the reads that follow.
	pthread_mutex_lock(&context->src_mutex);
	if (context->update_in_progress || (!context->parent_active && !context->parent_showing)) {
		pthread_mutex_unlock(&context->src_mutex);
		return;
	}
	if (context->source_texture_invalidated) {
		invalidatedSourceTexture = context->source_texture;
		invalidatedCandidateTexture = context->candidate_texture;
		context->source_texture = nullptr;
		context->candidate_texture = nullptr;
		context->src_width = 0;
		context->src_height = 0;
	}
	obs_source_t *video = context->video_source_current ? obs_source_get_ref(context->video) : nullptr;
	uint64_t resourceGenerationSnapshot = context->resource_generation;
	// The video child outlives the resource that created it, so a still-loaded video source says
	// nothing about whether the CURRENT resource is a video. Gate the queries below on the
	// resource, or an image resource would report the previous video's stale media state.
	const bool videoResourceSnapshot = context->resource_type == resource_type_t::RT_Video && context->motion_enabled;
	const bool firstFrameReadySnapshot = context->first_video_frame_ready;
	pthread_mutex_unlock(&context->src_mutex);
	if (invalidatedSourceTexture || invalidatedCandidateTexture) {
		obs_enter_graphics();
		gs_texture_destroy(invalidatedSourceTexture);
		gs_texture_destroy(invalidatedCandidateTexture);
		obs_leave_graphics();
	}

	// Query the child outside src_mutex: obs_source_media_get_state() takes the child's own
	// locks, and holding ours across that only widens the window for lock inversion. Both reads
	// are re-validated against resource_generation below before anything acts on them.
	const bool videoQueryable = video && videoResourceSnapshot;
	// "A frame was queued" (obs_source_get_width() > 0) is NOT "a frame can be drawn": the child
	// renders from the frame its own tick selected (cur_async_frame), and the tick order between
	// this source and the child is arbitrary. Opening the render gate on width alone can publish
	// one fully transparent candidate -- the canvas hole behind 's "blank source"
	// phase, which lets whatever sits below this source (e.g. a camera) bleed through for a
	// frame. So while waiting, take the child's selected frame and push it back through
	// obs_source_set_video_frame() (the seek-preview path, which uploads it to the child's async
	// textures synchronously) before declaring the first frame ready: by the time the gate opens
	// the child's texture provably has content. obs_source_get_frame() consumes the selected
	// frame, which is only safe here because the child is not presented while waiting; once
	// ready flips, playback runs unprobed.
	bool videoHasFrame = false;
	if (videoQueryable && !firstFrameReadySnapshot) {
		if (obs_source_frame *firstFrame = obs_source_get_frame(video)) {
			obs_source_set_video_frame(video, firstFrame);
			obs_source_release_frame(video, firstFrame);
			videoHasFrame = true;
		}
	}
	const bool videoErrorState = videoQueryable && obs_source_media_get_state(video) == OBS_MEDIA_STATE_ERROR;

	// resource_type/motion_enabled/render_video/source_texture_clear are all written from the UI
	// thread (update()), so the presented-source decision is made from one locked read of them
	// rather than tearing across separate live reads. Bailing out when resource_generation moved
	// discards the two reads above, which were taken outside the lock. The active-state commit
	// (refresh_child_active_locked) happens in this SAME critical section, right after
	// first_video_frame_ready is updated -- not from a snapshot applied later -- so a concurrent
	// activate()/deactivate() can't land in an unlocked gap and have its own commit immediately
	// undone by this tick acting on stale parent_active/first_video_frame_ready values.
	pthread_mutex_lock(&context->src_mutex);
	if (context->update_in_progress || context->resource_generation != resourceGenerationSnapshot) {
		pthread_mutex_unlock(&context->src_mutex);
		obs_source_release(video);
		return;
	}
	context->video_error = videoErrorState;
	// Committed here rather than right after the query, so a resource swapped in during the
	// unlocked window cannot inherit the outgoing video's error state: latching the flag on a
	// stale ERROR would suppress the warning for the replacement's own first failure.
	bool logMediaError = false;
	if (videoErrorState) {
		logMediaError = !context->media_error_logged;
		context->media_error_logged = true;
	} else {
		context->media_error_logged = false;
	}
	if (videoHasFrame && context->resource_type == resource_type_t::RT_Video && !context->first_video_frame_ready) {
		context->first_video_frame_ready = true;
	}
	const bool videoFrameReady = context->first_video_frame_ready;
	const bool isVideo = context->resource_type == resource_type_t::RT_Video && context->motion_enabled;
	const present_source_t present = bkg::decide_present_source(context->presentation_inputs_locked());
	context->refresh_child_active_locked();
	pthread_mutex_unlock(&context->src_mutex);

	if (logMediaError) {
		PLS_PLUGIN_WARN("background template video state error");
	}

	switch (present) {
	case present_source_t::Image:
		background_template_source_render(data, context->image, resourceGenerationSnapshot, true);
		break;
	case present_source_t::Video:
		if (video) {
			background_template_source_render(data, video, resourceGenerationSnapshot, false);
		}
		break;
	case present_source_t::Hold:
		// Publish nothing: the previous resource's last frame stays on screen until the
		// incoming video opens the render gate. Rendering the image child here is what made
		// MY items flash a thumbnail of the incoming video.
		break;
	case present_source_t::Clear: {
		gs_texture_t *sourceTexture = nullptr;
		gs_texture_t *candidateTexture = nullptr;
		pthread_mutex_lock(&context->src_mutex);
		if (!context->update_in_progress && context->resource_generation == resourceGenerationSnapshot && context->resource_type == resource_type_t::RT_Unknown &&
		    context->source_texture_clear) {
			sourceTexture = context->source_texture;
			candidateTexture = context->candidate_texture;
			context->source_texture = nullptr;
			context->candidate_texture = nullptr;
			context->source_texture_clear = false;
			context->src_width = 0;
			context->src_height = 0;
		}
		pthread_mutex_unlock(&context->src_mutex);

		if (sourceTexture || candidateTexture) {
			obs_enter_graphics();
			gs_texture_destroy(sourceTexture);
			gs_texture_destroy(candidateTexture);
			obs_leave_graphics();
		}
		break;
	}
	}

	if (isVideo) {
		// Opening the render gate one tick after the first frame is deliberate; see the
		// renderVideoGate note in bkg-presentation-rules.hpp.
		pthread_mutex_lock(&context->src_mutex);
		if (context->resource_generation == resourceGenerationSnapshot && context->render_video != videoFrameReady) {
			context->render_video = videoFrameReady;
			context->resource_generation++;
		}
		pthread_mutex_unlock(&context->src_mutex);
	}

	obs_source_release(video);
}

void background_template_source_activate(void *data)
{
	auto context = static_cast<background_template_source *>(data);

	pthread_mutex_lock(&context->src_mutex);
	context->parent_active = true;
	context->refresh_child_active_locked();
	pthread_mutex_unlock(&context->src_mutex);
	context->sync_video_playback_state();
	refresh_local_image_poll(context);
}

void background_template_source_deactivate(void *data)
{
	auto context = static_cast<background_template_source *>(data);

	pthread_mutex_lock(&context->src_mutex);
	context->parent_active = false;
	context->refresh_child_active_locked();
	pthread_mutex_unlock(&context->src_mutex);
	context->sync_video_playback_state();
	refresh_local_image_poll(context);
}

void background_template_source_show(void *data)
{
	auto context = static_cast<background_template_source *>(data);
	pthread_mutex_lock(&context->src_mutex);
	context->parent_showing = true;
	context->refresh_child_active_locked();
	pthread_mutex_unlock(&context->src_mutex);
	context->sync_video_playback_state();
	refresh_local_image_poll(context);
}

void background_template_source_hide(void *data)
{
	auto context = static_cast<background_template_source *>(data);
	pthread_mutex_lock(&context->src_mutex);
	context->parent_showing = false;
	context->refresh_child_active_locked();
	pthread_mutex_unlock(&context->src_mutex);
	context->sync_video_playback_state();
	refresh_local_image_poll(context);
}

void background_template_source_play_pause(void *data, bool pause)
{
	auto context = static_cast<background_template_source *>(data);

	if (obs_source_t *video = context->get_video_ref()) {
		obs_source_media_play_pause(video, pause);
		obs_source_release(video);
	}
}

void background_template_source_restart(void *data)
{
	auto context = static_cast<background_template_source *>(data);

	if (obs_source_t *video = context->get_video_ref()) {
		obs_source_media_restart(video);
		obs_source_release(video);
	}
}

void background_template_source_stop(void *data)
{
	auto context = static_cast<background_template_source *>(data);

	if (obs_source_t *video = context->get_video_ref()) {
		obs_source_media_stop(video);
		obs_source_release(video);
	}
}

int64_t background_template_source_get_duration(void *data)
{
	auto context = static_cast<background_template_source *>(data);

	if (obs_source_t *video = context->get_video_ref()) {
		int64_t duration = obs_source_media_get_duration(video);
		obs_source_release(video);
		return duration;
	}
	return -1;
}

int64_t background_template_source_get_time(void *data)
{
	auto context = static_cast<background_template_source *>(data);

	if (obs_source_t *video = context->get_video_ref()) {
		int64_t time = obs_source_media_get_time(video);
		obs_source_release(video);
		return time;
	}
	return 0;
}

void background_template_source_set_time(void *data, int64_t ms)
{
	auto context = static_cast<background_template_source *>(data);

	if (obs_source_t *video = context->get_video_ref()) {
		obs_source_media_set_time(video, ms);
		obs_source_release(video);
	}
}

enum obs_media_state background_template_source_get_state(void *data)
{
	auto context = static_cast<background_template_source *>(data);

	if (obs_source_t *video = context->get_video_ref()) {
		enum obs_media_state state = obs_source_media_get_state(video);
		obs_source_release(video);
		return state;
	}
	return OBS_MEDIA_STATE_NONE;
}

}

void bkg_source_stop_metadata_tasks()
{
	// In-flight filesystem calls can block indefinitely. The module and pool are
	// process-lifetime, and callbacks reject results after logical unload.
	local_image_metadata_stopping() = true;
	local_image_metadata_pool().clear();
}

void register_background_template_source()
{
	obs_source_info info = {};
	info.id = "prism_background_template_source";
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_SRGB;
	info.get_name = background_template_source_get_name;
	info.create = background_template_source_create;
	info.destroy = background_template_source_destroy;
	info.get_defaults = background_template_source_defaults;
	info.get_properties = background_template_source_properties;
	info.activate = background_template_source_activate;
	info.deactivate = background_template_source_deactivate;
	info.show = background_template_source_show;
	info.hide = background_template_source_hide;
	info.video_render = background_template_source_video_render;
	info.video_tick = background_template_source_video_tick;
	info.get_width = background_template_source_get_width;
	info.get_height = background_template_source_get_height;
	info.update = background_template_source_update;
	info.media_play_pause = background_template_source_play_pause;
	info.media_restart = background_template_source_restart;
	info.media_stop = background_template_source_stop;
	info.media_get_duration = background_template_source_get_duration;
	info.media_get_time = background_template_source_get_time;
	info.media_set_time = background_template_source_set_time;
	info.media_get_state = background_template_source_get_state;
	info.get_dark_icon = [](void *) -> const char * { return obs_module_file("resources/images/Dark/icon-source-bgtemplate_dark.svg"); };
	info.get_light_icon = [](void *) -> const char * { return obs_module_file("resources/images/Light/icon-source-bgtemplate_light.svg"); };
	info.icon_type = OBS_ICON_TYPE_CUSTOM;

	obs_register_source(&info);
}
