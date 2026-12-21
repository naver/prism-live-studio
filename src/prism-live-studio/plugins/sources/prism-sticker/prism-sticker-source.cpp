/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

struct LocalImageFileDeleter {
	void operator()(gs_image_file_ex_t *image) const
	{
		if (!image)
			return;
		gs_image_file_ex_free(image);
		delete image;
	}
};

using LocalImageFile = std::unique_ptr<gs_image_file_ex_t, LocalImageFileDeleter>;

constexpr uint32_t kPrismMediaRenderSkipFrames = 5;

struct ImageReloadState {
	std::mutex mutex;
	bool workerRunning{};
	bool stopping{};
	bool pendingReady{};
	uint64_t generation{};
	uint64_t workerGeneration{};
	QString queuedFile;
	QString pendingFile;
	time_t pendingTimestamp{-1};
	uint64_t pendingGeneration{};
	bool pendingForce{};
	LocalImageFile pendingImage;
};

struct PrismMediaScanState {
	std::mutex mutex;
	std::atomic<uint64_t> generation{};
	bool pendingReady{};
	bool scalerFree{};
	bool scanComplete{};
	bool identityMatches{};
};

QThreadPool prismMediaScanPool;

struct StickerSource {
	obs_source_t *source{};
	obs_source_t *media{};
	obs_source_t *image{};
	gs_texture_t *sourceTexture{};
	gs_image_file_ex_t imageData{};
	bool imageFile{};
	QString mediaFile;
	QString previewFile;
	QString lastMediaFile;
	// format-scan result keyed by path AND file identity
	// (mtime+size), so a regenerated same-path cache invalidates the cached
	// result while ordinary ticks/loop updates reuse it.
	QString scannedMediaFile;
	qint64 scannedMediaMtime{};
	qint64 scannedMediaSize{};
	bool mediaNeedsNormalization{};
	bool mediaScanFailed{};
	bool mediaScanPending{};
	std::shared_ptr<PrismMediaScanState> mediaScanState{std::make_shared<PrismMediaScanState>()};
	uint32_t mediaScanFailureCount{};
	float mediaFileCheckElapsed{};
	QString lastPreviewFile;
	time_t imageFileFileTimestamp{-1};
	float imageFileUpdateTimeElapsed{};
	uint64_t imageFileLastTime{};
	uint32_t prismMediaRenderSkipFrames{};
	// Touched on any thread (sourceRender reads them lock-free); keep atomic.
	std::atomic<uint32_t> cx{1};
	std::atomic<uint32_t> cy{1};
	bool loop{true};
	bool unloadWhenHidden{};
	bool imageFileActive{};
	bool parentActive{};
	bool mediaPausedWhenHidden{};
	// Render reads this flag inside the graphics context without taking updateMutex.
	std::atomic<bool> renderImage{};
	std::shared_ptr<ImageReloadState> imageReloadState{std::make_shared<ImageReloadState>()};
	uint64_t imageReloadGeneration{};
	bool firstInit{true};
	bool landscape{};
	std::mutex updateMutex;
};

const char *sourceName(void *)
{
	return obs_module_text("Sticker.SourceName");
}

QString dataString(obs_data_t *settings, const char *key)
{
	return obs_data_get_string(settings, key);
}

time_t modifiedTimestamp(const char *filename)
{
	struct stat stats = {};
	if (!filename || !*filename || os_stat(filename, &stats) != 0) {
		return -1;
	}
	return stats.st_mtime;
}

QString localStickerPath(const QString &path)
{
	const QString native = QDir::fromNativeSeparators(path);
	if (native.isEmpty() || native.startsWith("//") || native.startsWith("\\\\") || native.startsWith(':') || native.contains("://") || QUrl(native).scheme().size() > 1)
		return {};
	return QFileInfo(native).absoluteFilePath();
}

QString firstLocalStickerPath(obs_data_t *settings, std::initializer_list<const char *> keys)
{
	QString firstPath;
	for (const char *key : keys) {
		const QString path = localStickerPath(dataString(settings, key));
		if (path.isEmpty())
			continue;
		if (QFileInfo(path).isFile())
			return path;
		if (firstPath.isEmpty())
			firstPath = path;
	}
	return firstPath;
}

QString selectedCanvasPath(obs_data_t *settings, const char *landscape, const char *portrait, const char *fallback)
{
	return isLandscapeCanvas() ? firstLocalStickerPath(settings, {landscape, portrait, fallback}) :
				     firstLocalStickerPath(settings, {portrait, landscape, fallback});
}

bool isStickerImage(const QString &path)
{
	static const QStringList extensions{"bmp", "gif", "jpeg", "jpg", "png", "webp"};
	return extensions.contains(QFileInfo(path).suffix(), Qt::CaseInsensitive);
}

void copyPrivateString(obs_data_t *settings, obs_data_t *privateSettings, const char *key)
{
	const QString value = obs_data_get_string(privateSettings, key);
	if (!value.isEmpty()) {
		obs_data_set_string(settings, key, value.toUtf8().constData());
	}
}

void restoreLegacyPrivateSettings(obs_source_t *source, obs_data_t *settings)
{
	if (obs_data_has_user_value(settings, "local_file") || !selectedCanvasPath(settings, "landscapeVideo", "portraitVideo", "media_file").isEmpty()) {
		return;
	}

	obs_data_t *privateSettings = obs_source_get_private_settings(source);
	if (!privateSettings) {
		return;
	}

	copyPrivateString(settings, privateSettings, "landscapeVideo");
	copyPrivateString(settings, privateSettings, "portraitVideo");
	copyPrivateString(settings, privateSettings, "landscapeImage");
	copyPrivateString(settings, privateSettings, "portraitImage");
	obs_data_release(privateSettings);
}

QThreadPool imageReloadPool;

void invalidateImageReload(StickerSource *sticker)
{
	++sticker->imageReloadGeneration;
	if (!sticker->imageReloadState)
		return;

	std::lock_guard<std::mutex> lock(sticker->imageReloadState->mutex);
	sticker->imageReloadState->generation = sticker->imageReloadGeneration;
	sticker->imageReloadState->queuedFile.clear();
	sticker->imageReloadState->pendingReady = false;
	sticker->imageReloadState->pendingFile.clear();
	sticker->imageReloadState->pendingImage.reset();
}

void stopImageReload(StickerSource *sticker)
{
	if (!sticker->imageReloadState)
		return;

	auto state = std::move(sticker->imageReloadState);
	std::lock_guard<std::mutex> lock(state->mutex);
	state->stopping = true;
	state->queuedFile.clear();
	state->pendingReady = false;
	state->pendingImage.reset();
}

void requestImageReload(StickerSource *sticker, bool force)
{
	QString file = sticker->mediaFile;
	if (file.isEmpty() || !sticker->imageReloadState)
		return;

	auto state = sticker->imageReloadState;
	const time_t expectedTimestamp = sticker->imageFileFileTimestamp;
	uint64_t generation = sticker->imageReloadGeneration;
	{
		std::lock_guard<std::mutex> lock(state->mutex);
		if (state->stopping)
			return;
		if (state->workerRunning) {
			if (force && state->workerGeneration != generation)
				state->queuedFile = file;
			return;
		}
		state->workerRunning = true;
		state->workerGeneration = generation;
	}

	auto reload = [state, file, expectedTimestamp, generation, force]() mutable {
		for (;;) {
			{
				std::lock_guard<std::mutex> lock(state->mutex);
				if (state->stopping || (state->generation != generation && state->queuedFile.isEmpty())) {
					state->workerRunning = false;
					return;
				}
				if (!state->queuedFile.isEmpty()) {
					file = std::move(state->queuedFile);
					state->queuedFile.clear();
					generation = state->generation;
					state->workerGeneration = generation;
					force = true;
				}
			}
			const time_t timestamp = modifiedTimestamp(file.toUtf8().constData());
			const bool changed = force || timestamp != expectedTimestamp;
			LocalImageFile image;
			if (changed && timestamp >= 0) {
				image.reset(new gs_image_file_ex_t{});
				gs_image_file_ex_init(image.get(), file.toUtf8().constData(), GS_IMAGE_ALPHA_STRAIGHT);
				if (!image->loaded)
					image.reset();
			}

			std::lock_guard<std::mutex> lock(state->mutex);
			if (!state->stopping && state->generation == generation && changed) {
				state->pendingFile = file;
				state->pendingTimestamp = timestamp;
				state->pendingGeneration = generation;
				state->pendingForce = force;
				state->pendingImage = std::move(image);
				state->pendingReady = true;
			}
			if (state->stopping || state->queuedFile.isEmpty()) {
				state->workerRunning = false;
				return;
			}
		}
	};
	imageReloadPool.start(std::move(reload));
}

void applyPendingImageReload(StickerSource *sticker)
{
	if (!sticker->imageReloadState)
		return;

	auto state = sticker->imageReloadState;
	LocalImageFile image;
	QString file;
	time_t timestamp = -1;
	uint64_t generation = 0;
	bool force = false;
	{
		std::lock_guard<std::mutex> lock(state->mutex);
		if (!state->pendingReady)
			return;
		file = state->pendingFile;
		timestamp = state->pendingTimestamp;
		generation = state->pendingGeneration;
		force = state->pendingForce;
		image = std::move(state->pendingImage);
		state->pendingReady = false;
	}

	if (generation != sticker->imageReloadGeneration || file != sticker->mediaFile)
		return;
	if (!force && timestamp == sticker->imageFileFileTimestamp)
		return;
	if (timestamp >= 0 && !image) {
		blog(LOG_WARNING, "[prism-sticker] cannot decode local sticker media: %s", qUtf8Printable(file));
		return;
	}

	obs_enter_graphics();
	if (image) {
		gs_image_file_ex_init_texture(image.get());
		if (!image->texture) {
			obs_leave_graphics();
			blog(LOG_WARNING, "[prism-sticker] cannot upload local sticker texture: %s", qUtf8Printable(file));
			return;
		}
	}
	gs_image_file_ex_free(&sticker->imageData);
	if (image) {
		sticker->imageData = *image;
		std::memset(image.get(), 0, sizeof(*image));
	}
	obs_leave_graphics();

	sticker->imageFileFileTimestamp = timestamp;
	sticker->imageFileLastTime = 0;
	sticker->imageFileUpdateTimeElapsed = 0;
	if (!sticker->imageData.texture && !file.isEmpty())
		blog(LOG_WARNING, "[prism-sticker] invalid or missing local sticker media: %s", qUtf8Printable(file));
}

void unloadImageFile(StickerSource *sticker)
{
	obs_enter_graphics();
	gs_image_file_ex_free(&sticker->imageData);
	obs_leave_graphics();
	sticker->imageFileFileTimestamp = -1;
	sticker->imageFileLastTime = 0;
}

void loadImageFile(StickerSource *sticker)
{
	sticker->imageFileFileTimestamp = -1;
	sticker->imageFileUpdateTimeElapsed = 0;
	requestImageReload(sticker, true);
}

void releasePrismMedia(StickerSource *sticker)
{
	if (!sticker->media)
		return;

	obs_source_dec_active(sticker->media);
	if (sticker->parentActive)
		obs_source_dec_active(sticker->media);
	obs_source_release(sticker->media);
	sticker->media = nullptr;
	sticker->mediaPausedWhenHidden = false;
}

void invalidatePrismMediaScan(StickerSource *sticker)
{
	auto state = sticker->mediaScanState;
	++state->generation;
	std::lock_guard<std::mutex> lock(state->mutex);
	state->pendingReady = false;
	sticker->mediaScanPending = false;
}

void clearPrismMedia(StickerSource *sticker)
{
	invalidatePrismMediaScan(sticker);
	if (sticker->sourceTexture) {
		obs_enter_graphics();
		gs_texture_destroy(sticker->sourceTexture);
		// Null inside the graphics context: sourceRender reads this pointer lock-free
		// and only runs inside its own graphics section. Nulling after obs_leave_graphics
		// would leave a window where render reads a destroyed-but-non-null texture.
		sticker->sourceTexture = nullptr;
		obs_leave_graphics();
	}
	releasePrismMedia(sticker);
	sticker->scannedMediaFile.clear();
	sticker->scannedMediaMtime = 0;
	sticker->scannedMediaSize = 0;
	sticker->mediaNeedsNormalization = false;
	sticker->mediaScanFailed = false;
	sticker->mediaFileCheckElapsed = 0.0f;
	sticker->mediaScanFailureCount = 0;
	sticker->prismMediaRenderSkipFrames = 0;
	if (sticker->image) {
		obs_source_release(sticker->image);
		sticker->image = nullptr;
	}
}

void updateDimensions(StickerSource *sticker)
{
	uint32_t width = 0;
	uint32_t height = 0;
	if (sticker->imageFile) {
		width = sticker->imageData.cx;
		height = sticker->imageData.cy;
	} else {
		width = sticker->media ? obs_source_get_width(sticker->media) : 0;
		height = sticker->media ? obs_source_get_height(sticker->media) : 0;
		if ((!width || !height) && sticker->image) {
			width = obs_source_get_width(sticker->image);
			height = obs_source_get_height(sticker->image);
		}
	}
	if ((!width || !height) && !sticker->imageFile && sticker->sourceTexture && (sticker->mediaScanPending || sticker->media))
		return;
	sticker->cx = width ? width : 1;
	sticker->cy = height ? height : 1;
}

void requestPrismMediaScan(StickerSource *sticker, qint64 mediaMtime, qint64 mediaSize)
{
	invalidatePrismMediaScan(sticker);
	auto state = sticker->mediaScanState;
	const uint64_t generation = state->generation;
	const QString file = sticker->mediaFile;
	sticker->scannedMediaFile = file;
	sticker->scannedMediaMtime = mediaMtime;
	sticker->scannedMediaSize = mediaSize;
	sticker->mediaScanPending = true;
	sticker->mediaScanFailed = false;
	sticker->mediaNeedsNormalization = true;
	prismMediaScanPool.start([state, generation, file, mediaMtime, mediaSize]() {
		if (state->generation != generation)
			return;
		bool scanComplete = false;
		const bool scalerFree = mediaStreamIsScalerFree(file, &scanComplete, &state->generation, generation);
		const QFileInfo currentFile(file);
		const bool identityMatches = currentFile.exists() && currentFile.lastModified().toMSecsSinceEpoch() == mediaMtime && currentFile.size() == mediaSize;
		std::lock_guard<std::mutex> lock(state->mutex);
		if (state->generation != generation)
			return;
		state->scalerFree = scalerFree;
		state->scanComplete = scanComplete;
		state->identityMatches = identityMatches;
		state->pendingReady = true;
	});
}

bool updatePrismMediaVisibility(StickerSource *sticker)
{
	const bool showing = obs_source_showing(sticker->source);
	if (sticker->media) {
		if (!showing && !sticker->mediaPausedWhenHidden && obs_source_media_get_state(sticker->media) == OBS_MEDIA_STATE_PLAYING) {
			obs_source_media_play_pause(sticker->media, true);
			sticker->mediaPausedWhenHidden = true;
		} else if (showing && sticker->mediaPausedWhenHidden) {
			if (obs_source_media_get_state(sticker->media) == OBS_MEDIA_STATE_PAUSED)
				obs_source_media_play_pause(sticker->media, false);
			sticker->mediaPausedWhenHidden = false;
		}
	}
	return showing;
}

void updateMedia(StickerSource *sticker, bool lastLoop)
{
	if (sticker->mediaFile.isEmpty())
		return;

	// A changing frame format is unsafe for the OBS media decoder; keep the poster while scanning.
	QFileInfo mediaFileInfo(sticker->mediaFile);
	const bool mediaFileExists = mediaFileInfo.exists();
	const qint64 mediaMtime = mediaFileExists ? mediaFileInfo.lastModified().toMSecsSinceEpoch() : 0;
	const qint64 mediaSize = mediaFileExists ? mediaFileInfo.size() : 0;
	const bool mediaIdentityChanged = mediaFileIdentityChanged(sticker->scannedMediaFile, sticker->scannedMediaMtime, sticker->scannedMediaSize,
								      sticker->mediaFile, mediaMtime, mediaSize);
	if (mediaIdentityChanged || (sticker->mediaScanFailed && !sticker->mediaScanPending &&
				    sticker->mediaFileCheckElapsed >= mediaScanRetryInterval(sticker->mediaScanFailureCount))) {
		if (mediaIdentityChanged)
			sticker->mediaScanFailureCount = 0;
		requestPrismMediaScan(sticker, mediaMtime, mediaSize);
	}

	// A local file may be replaced at the same path after the source
	// was loaded. The private ffmpeg child must not keep decoding the old file.
	if (mediaIdentityChanged || sticker->mediaNeedsNormalization)
		releasePrismMedia(sticker);

	if (sticker->mediaScanPending || sticker->mediaNeedsNormalization) {
		updateDimensions(sticker);
		return;
	}

	if (sticker->media) {
		const obs_media_state mediaState = obs_source_media_get_state(sticker->media);
		if (lastLoop != sticker->loop && sticker->loop &&
		    (mediaState == OBS_MEDIA_STATE_STOPPED || mediaState == OBS_MEDIA_STATE_ERROR || mediaState == OBS_MEDIA_STATE_NONE)) {
			blog(LOG_INFO, "[prism-sticker] recreating media child for state=%d", static_cast<int>(mediaState));
			releasePrismMedia(sticker);
		} else if (lastLoop != sticker->loop) {
			obs_data_t *mediaSettings = obs_source_get_settings(sticker->media);
			obs_data_set_bool(mediaSettings, "looping", sticker->loop);
			obs_source_update(sticker->media, mediaSettings);
			obs_data_release(mediaSettings);
		}
	}

	if (!sticker->media) {
		obs_data_t *settings = obs_data_create();
		obs_data_set_bool(settings, "looping", sticker->loop);
		obs_data_set_bool(settings, "is_local_file", true);
		obs_data_set_string(settings, "ffmpeg_options", "protocol_whitelist=file");
		obs_data_set_string(settings, "local_file", sticker->mediaFile.toUtf8().constData());
		obs_data_set_bool(settings, "restart_on_activate", false);
		// FFmpeg defers EOF cleanup; keeping the child alive prevents that cleanup
		// from destroying a freshly restarted media source when Loop is re-enabled.
		obs_data_set_bool(settings, "close_when_inactive", false);
		// File changes and loop re-enable release the child above; this path
		// creates the private child only when none exists (fresh selection or
		// first update).
		sticker->media = obs_source_create_private("ffmpeg_source", "prism-sticker media", settings);
		if (sticker->media) {
			// Resume can jump timestamps at the next loop; show the latest decoded frame without buffering that gap.
			obs_source_set_async_unbuffered(sticker->media, true);
			obs_source_inc_active(sticker->media);
			if (sticker->parentActive)
				obs_source_inc_active(sticker->media);
			if (!sticker->loop)
				obs_source_media_stop(sticker->media);
		}
		obs_data_release(settings);
	}
	updatePrismMediaVisibility(sticker);
	updateDimensions(sticker);
}

void applyPendingPrismMediaScan(StickerSource *sticker)
{
	bool scalerFree = false;
	bool scanComplete = false;
	bool identityMatches = false;
	{
		std::lock_guard<std::mutex> lock(sticker->mediaScanState->mutex);
		if (!sticker->mediaScanPending || !sticker->mediaScanState->pendingReady)
			return;
		sticker->mediaScanState->pendingReady = false;
		scalerFree = sticker->mediaScanState->scalerFree;
		scanComplete = sticker->mediaScanState->scanComplete;
		identityMatches = sticker->mediaScanState->identityMatches;
	}
	sticker->mediaScanPending = false;
	const QFileInfo currentFile(sticker->mediaFile);
	const bool identityChanged = mediaFileIdentityChanged(sticker->scannedMediaFile, sticker->scannedMediaMtime, sticker->scannedMediaSize, sticker->mediaFile,
							     currentFile.exists() ? currentFile.lastModified().toMSecsSinceEpoch() : 0, currentFile.exists() ? currentFile.size() : 0);
	if (!identityMatches || identityChanged) {
		// A stale result is not a failed scan; invalidate even if the old identity returns.
		sticker->scannedMediaFile.clear();
		if (currentFile.exists())
			updateMedia(sticker, sticker->loop);
		return;
	}
	sticker->mediaNeedsNormalization = !scalerFree;
	sticker->mediaScanFailed = !scanComplete;
	sticker->mediaScanFailureCount = scanComplete ? 0 : std::min(sticker->mediaScanFailureCount + 1, 6U);
	sticker->mediaFileCheckElapsed = 0.0f;
	if (!scanComplete) {
		blog(LOG_WARNING, "[prism-sticker] media scan failed; playback will retry: %s", qUtf8Printable(sticker->mediaFile));
		return;
	}
	if (!scalerFree)
		blog(LOG_WARNING, "[prism-sticker] skipping playback of media needing swscale normalization: %s", qUtf8Printable(sticker->mediaFile));
	updateMedia(sticker, sticker->loop);
}

void updateImage(StickerSource *sticker)
{
	if (sticker->previewFile.isEmpty()) {
		return;
	}

	obs_data_t *settings = sticker->image ? obs_source_get_settings(sticker->image) : obs_data_create();
	obs_data_set_string(settings, "file", sticker->previewFile.toUtf8().constData());
	obs_data_set_bool(settings, "unload", false);

	if (sticker->image) {
		if (sticker->lastPreviewFile != sticker->previewFile) {
			obs_source_update(sticker->image, settings);
		}
	} else {
		sticker->image = obs_source_create_private("image_source", "prism-sticker poster", settings);
	}
	obs_data_release(settings);
	updateDimensions(sticker);
}

void readLocalSettings(StickerSource *sticker, obs_data_t *settings)
{
	const bool hasSelection = obs_data_has_user_value(settings, "local_file");
	QString path;
	if (hasSelection)
		path = localStickerPath(dataString(settings, "local_file"));
	else if (!dataString(settings, "file").isEmpty())
		path = firstLocalStickerPath(settings, {"media_file", "file"});
	else
		path = selectedCanvasPath(settings, "landscapeVideo", "portraitVideo", "media_file");

	sticker->imageFile = isStickerImage(path);
	static const QStringList videoFormats{"mp4", "mov", "mkv", "webm"};
	if (!sticker->imageFile && !videoFormats.contains(QFileInfo(path).suffix(), Qt::CaseInsensitive))
		path.clear();
	sticker->mediaFile = path;
	sticker->previewFile = hasSelection ? QString{} : selectedCanvasPath(settings, "landscapeImage", "portraitImage", "preview_file");
	sticker->loop = obs_data_get_bool(settings, "loop");
	sticker->unloadWhenHidden = obs_data_get_bool(settings, "unload_when_hidden") || obs_data_get_bool(settings, "unload");
}

void sourceUpdate(void *data, obs_data_t *settings)
{
	auto *sticker = static_cast<StickerSource *>(data);
	std::lock_guard<std::mutex> lock(sticker->updateMutex);
	const bool lastLoop = sticker->loop;
	const bool wasImage = sticker->imageFile;
	const uint32_t lastWidth = sticker->cx;
	const uint32_t lastHeight = sticker->cy;
	sticker->lastMediaFile = sticker->mediaFile;
	sticker->lastPreviewFile = sticker->previewFile;

	readLocalSettings(sticker, settings);
	sticker->mediaFileCheckElapsed = 0.0f;
	const bool keepPreviousPrismFrame = sticker->media && sticker->sourceTexture && !wasImage && !sticker->imageFile && !sticker->mediaFile.isEmpty() && QFile::exists(sticker->mediaFile) &&
		(sticker->lastMediaFile != sticker->mediaFile || lastLoop != sticker->loop);
	if (keepPreviousPrismFrame) {
		sticker->prismMediaRenderSkipFrames = kPrismMediaRenderSkipFrames;
	}
	if (wasImage != sticker->imageFile || sticker->lastMediaFile != sticker->mediaFile)
		invalidateImageReload(sticker);
	sticker->renderImage = sticker->imageFile;
	if (sticker->imageFile) {
		clearPrismMedia(sticker);
		if (sticker->mediaFile.isEmpty() || !QFile::exists(sticker->mediaFile)) {
			unloadImageFile(sticker);
		} else if (wasImage != sticker->imageFile || sticker->lastMediaFile != sticker->mediaFile) {
			if (!sticker->unloadWhenHidden || obs_source_showing(sticker->source)) {
				loadImageFile(sticker);
			} else {
				unloadImageFile(sticker);
			}
		} else if (sticker->unloadWhenHidden && !obs_source_showing(sticker->source)) {
			unloadImageFile(sticker);
		} else if ((!sticker->unloadWhenHidden || obs_source_showing(sticker->source)) && !sticker->imageData.texture) {
			loadImageFile(sticker);
		}
		updateDimensions(sticker);
		return;
	}

	unloadImageFile(sticker);

	sticker->landscape = isLandscapeCanvas();

	if (sticker->mediaFile.isEmpty() || !QFile::exists(sticker->mediaFile))
		clearPrismMedia(sticker);
	else
		updateMedia(sticker, lastLoop);
	if (sticker->previewFile.isEmpty() || !QFile::exists(sticker->previewFile)) {
		if (sticker->image) {
			obs_source_release(sticker->image);
			sticker->image = nullptr;
		}
	} else {
		updateImage(sticker);
	}
	updateDimensions(sticker);
	if (keepPreviousPrismFrame) {
		sticker->cx = lastWidth;
		sticker->cy = lastHeight;
	}
}

void sourceSave(void *data, obs_data_t *settings)
{
	auto *sticker = static_cast<StickerSource *>(data);
	obs_data_t *privateSettings = obs_source_get_private_settings(sticker->source);
	for (auto *values : {settings, privateSettings}) {
		if (!values)
			continue;
		for (const char *key : {"media_url", "original_url", "preview_url", "resourceUrl"})
			obs_data_unset_user_value(values, key);
		for (const char *key : {"local_file", "media_file", "preview_file", "file", "landscapeVideo", "portraitVideo", "landscapeImage", "portraitImage"}) {
			const QString path = dataString(values, key);
			if (!path.isEmpty() && localStickerPath(path).isEmpty())
				obs_data_set_string(values, key, "");
		}
	}
	obs_data_release(privateSettings);
}

void sourceDefaults(obs_data_t *settings)
{
	obs_data_set_default_bool(settings, "loop", true);
	obs_data_set_default_bool(settings, "unload_when_hidden", false);
}

obs_properties_t *sourceProperties(void *)
{
	auto *properties = obs_properties_create();
	obs_properties_add_path(properties, "local_file", obs_module_text("Sticker.SourceName"), OBS_PATH_FILE,
				"Media (*.bmp *.gif *.jpeg *.jpg *.png *.webp *.mp4 *.mov *.mkv *.webm)", nullptr);
	obs_properties_add_bool(properties, "loop", obs_module_text("Sticker.AnimationLoop"));
	return properties;
}

void *sourceCreate(obs_data_t *settings, obs_source_t *source)
{
	auto *sticker = new StickerSource{};
	sticker->source = source;
	sourceUpdate(sticker, settings);
	return sticker;
}

void sourceLoad(void *data, obs_data_t *settings)
{
	auto *sticker = static_cast<StickerSource *>(data);
	restoreLegacyPrivateSettings(sticker->source, settings);
	sourceUpdate(sticker, settings);
}

void sourceDestroy(void *data)
{
	auto *sticker = static_cast<StickerSource *>(data);
	stopImageReload(sticker);
	clearPrismMedia(sticker);
	unloadImageFile(sticker);
	delete sticker;
}

uint32_t sourceWidth(void *data)
{
	auto *sticker = static_cast<StickerSource *>(data);
	return sticker->cx;
}

uint32_t sourceHeight(void *data)
{
	auto *sticker = static_cast<StickerSource *>(data);
	return sticker->cy;
}

void sourceRender(void *data, gs_effect_t *effect)
{
	auto *sticker = static_cast<StickerSource *>(data);
	// No updateMutex here: render runs inside the graphics section while update
	// holds updateMutex and waits for that same section to end. The branch flag is
	// atomic, and texture members mutate only under the graphics context on both sides.
	const bool imageFile = sticker->renderImage;
	gs_texture_t *texture = imageFile ? sticker->imageData.texture : sticker->sourceTexture;
	if (!texture) {
		return;
	}

	const bool nonlinearFade = imageFile && gs_get_color_space() == GS_CS_SRGB;
	const bool previous = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(!nonlinearFade);

	// PRISM's offscreen target already contains premultiplied color.
	if (!imageFile) {
		gs_blend_state_push();
		gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
	}

	auto *param = gs_effect_get_param_by_name(effect, "image");
	if (nonlinearFade) {
		gs_effect_set_texture(param, texture);
	} else {
		gs_effect_set_texture_srgb(param, texture);
	}
	gs_draw_sprite(texture, 0, sticker->cx, sticker->cy);
	if (!imageFile)
		gs_blend_state_pop();
	gs_enable_framebuffer_srgb(previous);
}

void tickImageFile(StickerSource *sticker, float seconds)
{
	if (sticker->unloadWhenHidden && !obs_source_showing(sticker->source))
		return;
	sticker->imageFileUpdateTimeElapsed += seconds;
	applyPendingImageReload(sticker);

	if (sticker->imageFileUpdateTimeElapsed >= 1.0f) {
		sticker->imageFileUpdateTimeElapsed = 0.0f;
		requestImageReload(sticker, false);
	}

	const uint64_t frameTime = obs_get_video_frame_time();
	if (!sticker->imageFileActive) {
		if (sticker->imageData.is_animated_gif) {
			sticker->imageFileLastTime = frameTime;
		}
		sticker->imageFileActive = true;
	}

	if (sticker->imageFileLastTime && sticker->imageData.is_animated_gif) {
		const uint64_t elapsed = frameTime - sticker->imageFileLastTime;
		if (gs_image_file_ex_tick(&sticker->imageData, elapsed)) {
			obs_enter_graphics();
			gs_image_file_ex_update_texture(&sticker->imageData);
			obs_leave_graphics();
		}
	}

	sticker->imageFileLastTime = frameTime;
	updateDimensions(sticker);
}

void sourceTick(void *data, float seconds)
{
	auto *sticker = static_cast<StickerSource *>(data);
	if (!sticker) {
		return;
	}

	// Runs on the video thread outside the graphics context, so taking updateMutex
	// here is safe: sourceRender is the only callback inside the graphics section
	// and never locks it (every holder enters graphics only after acquiring it).
	std::unique_lock<std::mutex> lock(sticker->updateMutex);
	if (sticker->renderImage) {
		tickImageFile(sticker, seconds);
		return;
	}
	if (!updatePrismMediaVisibility(sticker))
		return;
	applyPendingPrismMediaScan(sticker);

	const bool landscape = isLandscapeCanvas();
	if (sticker->firstInit || sticker->landscape != landscape) {
		sticker->firstInit = false;
		lock.unlock();
		// obs_source_update re-enters sourceUpdate synchronously; updateMutex is not
		// recursive, so call it unlocked. The fresh state applies from the next tick.
		obs_data_t *settings = obs_source_get_settings(sticker->source);
		obs_source_update(sticker->source, settings);
		obs_data_release(settings);
		return;
	}

	const float mediaCheckInterval = sticker->mediaScanFailed ? mediaScanRetryInterval(sticker->mediaScanFailureCount) : 0.25f;
	sticker->mediaFileCheckElapsed += seconds;
	if (!sticker->mediaFile.isEmpty() && sticker->mediaFileCheckElapsed >= mediaCheckInterval) {
		QFileInfo mediaFileInfo(sticker->mediaFile);
		if (mediaFileInfo.exists()) {
			const qint64 mediaMtime = mediaFileInfo.lastModified().toMSecsSinceEpoch();
			const qint64 mediaSize = mediaFileInfo.size();
			const bool mediaIdentityChanged =
				mediaFileIdentityChanged(sticker->scannedMediaFile, sticker->scannedMediaMtime, sticker->scannedMediaSize, sticker->mediaFile, mediaMtime, mediaSize);
			if (mediaIdentityChanged || sticker->mediaScanFailed) {
				blog(LOG_INFO, "[prism-sticker] media file changed; refreshing source: %s", qUtf8Printable(sticker->mediaFile));
				updateMedia(sticker, sticker->loop);
			}
			if (!sticker->image && !sticker->previewFile.isEmpty() && QFile::exists(sticker->previewFile))
				updateImage(sticker);
		}
		sticker->mediaFileCheckElapsed = 0.0f;
	}

	// skipped pal8 media has no child. Keep ticking so the poster
	// image renders; only return when there is nothing to show at all.
	if (!sticker->media && !sticker->image) {
		return;
	}

	if (sticker->prismMediaRenderSkipFrames) {
		--sticker->prismMediaRenderSkipFrames;
		return;
	}

	updateDimensions(sticker);
	if (!sticker->image && sticker->media && (!obs_source_get_width(sticker->media) || !obs_source_get_height(sticker->media)))
		return;

	obs_enter_graphics();
	if (!sticker->sourceTexture) {
		sticker->sourceTexture = gs_texture_create(sticker->cx, sticker->cy, GS_RGBA, 1, nullptr, GS_RENDER_TARGET);
	} else if (gs_texture_get_width(sticker->sourceTexture) != sticker->cx || gs_texture_get_height(sticker->sourceTexture) != sticker->cy) {
		gs_texture_destroy(sticker->sourceTexture);
		sticker->sourceTexture = gs_texture_create(sticker->cx, sticker->cy, GS_RGBA, 1, nullptr, GS_RENDER_TARGET);
	}
	if (!sticker->sourceTexture) {
		obs_leave_graphics();
		return;
	}

	struct vec4 clearColor = {};
	vec4_set(&clearColor, 0.0f, 0.0f, 0.0f, 0.0f);
	gs_viewport_push();
	gs_projection_push();
	gs_texture_t *previousTarget = gs_get_render_target();
	gs_set_render_target(sticker->sourceTexture, nullptr);
	gs_clear(GS_CLEAR_COLOR, &clearColor, 1.0f, 0);
	gs_enable_depth_test(false);
	gs_set_cull_mode(GS_NEITHER);
	gs_ortho(0.0f, static_cast<float>(sticker->cx), 0.0f, static_cast<float>(sticker->cy), -100.0f, 100.0f);
	gs_set_viewport(0, 0, sticker->cx, sticker->cy);
	// with media skipped (pal8 normalization pending) the poster
	// image is the visible content. Poster wins when media is absent or loop is
	// off (legacy loop-off behavior shows the poster once animation ends).
	if (sticker->image && (!sticker->media || !sticker->loop)) {
		obs_source_video_render(sticker->image);
	} else if (sticker->media) {
		obs_source_video_render(sticker->media);
	}

	gs_set_render_target(previousTarget, nullptr);
	gs_projection_pop();
	gs_viewport_pop();
	obs_leave_graphics();
}

void sourceShow(void *data)
{
	// Fired from the video thread outside the graphics context (obs_source_video_tick).
	auto *sticker = static_cast<StickerSource *>(data);
	if (!sticker) {
		return;
	}
	std::lock_guard<std::mutex> lock(sticker->updateMutex);
	if (sticker->renderImage && sticker->unloadWhenHidden) {
		invalidateImageReload(sticker);
		requestImageReload(sticker, true);
	}
}

void sourceHide(void *data)
{
	auto *sticker = static_cast<StickerSource *>(data);
	if (!sticker) {
		return;
	}
	std::lock_guard<std::mutex> lock(sticker->updateMutex);
	if (sticker->renderImage && sticker->unloadWhenHidden) {
		invalidateImageReload(sticker);
		unloadImageFile(sticker);
	}
}

void sourceActivate(void *data)
{
	auto *sticker = static_cast<StickerSource *>(data);
	if (!sticker) {
		return;
	}
	std::lock_guard<std::mutex> lock(sticker->updateMutex);
	sticker->parentActive = true;
	if (!sticker->renderImage && sticker->media) {
		obs_source_inc_active(sticker->media);
	}
}

void sourceDeactivate(void *data)
{
	auto *sticker = static_cast<StickerSource *>(data);
	if (!sticker) {
		return;
	}
	std::lock_guard<std::mutex> lock(sticker->updateMutex);
	sticker->parentActive = false;
	if (!sticker->renderImage && sticker->media) {
		obs_source_dec_active(sticker->media);
	}
}
