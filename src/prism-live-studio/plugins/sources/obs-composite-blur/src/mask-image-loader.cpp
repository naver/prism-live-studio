// Derived from https://github.com/FiniteSingularity/obs-composite-blur, Copyright (C) FiniteSingularity, GPL-2.0

#include "mask-image-loader.h"

#include <QDateTime>
#include <QFileInfo>
#include <QThreadPool>
#include <util/bmem.h>

#include <atomic>
#include <memory>
#include <mutex>

namespace {
struct ImageDeleter {
	void operator()(gs_image_file_ex_t *image) const
	{
		// Worker images have never had a GPU texture.
		gs_image_file_ex_free(image);
		bfree(image);
	}
};
using Image = std::unique_ptr<gs_image_file_ex_t, ImageDeleter>;

struct MaskState {
	std::mutex mutex;
	QString path;
	QDateTime modified;
	qint64 size{-1};
	uint64_t generation{};
	bool pending{}, running{}, closed{};
	std::atomic<bool> has_ready{};
	Image ready;
};

QThreadPool mask_decode_pool;
std::mutex mask_decode_mutex;
std::atomic<bool> mask_decode_closed{};

void decode_masks(const std::shared_ptr<MaskState> &state)
{
	for (;;) {
		QString path;
		uint64_t generation;
		{
			std::lock_guard<std::mutex> lock(state->mutex);
			if (mask_decode_closed || state->closed || !state->pending) {
				state->running = false;
				return;
			}
			path = state->path;
			generation = state->generation;
			state->pending = false;
		}
		Image image(static_cast<gs_image_file_ex_t *>(
			bzalloc(sizeof(gs_image_file_ex_t))));
		gs_image_file_ex_init(image.get(), path.toUtf8().constData(),
				      GS_IMAGE_ALPHA_STRAIGHT);
		std::lock_guard<std::mutex> lock(state->mutex);
		if (!mask_decode_closed && !state->closed && generation == state->generation) {
			state->ready = std::move(image);
			state->has_ready.store(true, std::memory_order_release);
		}
	}
}
} // namespace

struct blur_mask_loader {
	std::shared_ptr<MaskState> state{std::make_shared<MaskState>()};
};

blur_mask_loader *blur_mask_loader_create(void)
{
	mask_decode_pool.setMaxThreadCount(1);
	return new blur_mask_loader;
}

void blur_mask_loader_destroy(blur_mask_loader *loader)
{
	if (!loader)
		return;
	{
		std::lock_guard<std::mutex> lock(loader->state->mutex);
		loader->state->closed = true;
		loader->state->ready.reset();
		loader->state->has_ready.store(false, std::memory_order_release);
	}
	delete loader;
}

void blur_mask_loader_request(blur_mask_loader *loader, const char *file)
{
	const QString path = QString::fromUtf8(file);
	const QFileInfo info(path);
	const QDateTime modified = path.isEmpty() ? QDateTime()
						  : info.lastModified();
	const qint64 size = path.isEmpty() ? -1 : info.size();
	auto state = loader->state;
	std::lock_guard<std::mutex> pool_lock(mask_decode_mutex);
	if (mask_decode_closed)
		return;
	std::lock_guard<std::mutex> lock(state->mutex);
	if (path == state->path && modified == state->modified &&
	    size == state->size)
		return;
	state->path = path;
	state->modified = modified;
	state->size = size;
	++state->generation;
	state->ready.reset();
	state->has_ready.store(false, std::memory_order_release);
	state->pending = !path.isEmpty();
	if (state->pending && !state->running) {
		state->running = true;
		mask_decode_pool.start([state]() { decode_masks(state); });
	}
}

gs_image_file_ex_t *blur_mask_loader_take(blur_mask_loader *loader)
{
	if (!loader->state->has_ready.load(std::memory_order_acquire))
		return nullptr;
	std::unique_lock<std::mutex> lock(loader->state->mutex, std::try_to_lock);
	if (!lock.owns_lock())
		return nullptr;
	loader->state->has_ready.store(false, std::memory_order_release);
	return loader->state->ready.release();
}

void blur_mask_loader_shutdown(void)
{
	{
		std::lock_guard<std::mutex> lock(mask_decode_mutex);
		mask_decode_closed = true;
		mask_decode_pool.clear();
	}
	mask_decode_pool.waitForDone();
}
