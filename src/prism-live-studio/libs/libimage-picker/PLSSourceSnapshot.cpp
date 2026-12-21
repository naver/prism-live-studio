/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "PLSSourceSnapshot.h"

#include <libutils-api.h>

#include <cstring>

PLSSourceSnapshot::PLSSourceSnapshot(obs_source_t *source, QObject *parent) : QObject(parent), m_source(source ? OBSGetWeakRef(source) : OBSWeakSource{}) {}

PLSSourceSnapshot::~PLSSourceSnapshot()
{
	cancel();
}

void PLSSourceSnapshot::start()
{
	if (!m_source || m_registered.exchange(true))
		return;
	m_stage = 0;
	obs_add_tick_callback(&PLSSourceSnapshot::tick, this);
}

void PLSSourceSnapshot::cancel()
{
	if (m_registered.exchange(false))
		obs_remove_tick_callback(&PLSSourceSnapshot::tick, this);

	obs_enter_graphics();
	destroyGraphicsObjects();
	obs_leave_graphics();
}

void PLSSourceSnapshot::tick(void *data, float)
{
	auto *snapshot = static_cast<PLSSourceSnapshot *>(data);
	if (!snapshot->m_registered)
		return;

	obs_enter_graphics();
	switch (snapshot->m_stage) {
	case 0:
		snapshot->capture();
		break;
	case 1:
		snapshot->stageTexture();
		break;
	case 2: {
		const QImage image = snapshot->copyImage();
		snapshot->finish(!image.isNull(), image, true);
		break;
	}
	default:
		break;
	}
	obs_leave_graphics();
	++snapshot->m_stage;
}

void PLSSourceSnapshot::capture()
{
	OBSSource source = OBSGetStrongRef(m_source);
	if (!source) {
		finish(false, {}, true);
		return;
	}

	m_width = obs_source_get_width(source);
	m_height = obs_source_get_height(source);
	if (!m_width || !m_height) {
		finish(false, {}, true);
		return;
	}

	const gs_color_space colorSpace = GS_CS_SRGB;
	const gs_color_format format = gs_get_format_from_space(colorSpace);
	m_textureRender = gs_texrender_create(format, GS_ZS_NONE);
	m_stageSurface = gs_stagesurface_create(m_width, m_height, format);
	if (!m_textureRender || !m_stageSurface || !gs_texrender_begin_with_color_space(m_textureRender, m_width, m_height, colorSpace)) {
		finish(false, {}, true);
		return;
	}

	vec4 clearColor;
	vec4_zero(&clearColor);
	gs_clear(GS_CLEAR_COLOR, &clearColor, 0.0f, 0);
	gs_ortho(0.0f, float(m_width), 0.0f, float(m_height), -100.0f, 100.0f);
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);
	obs_source_video_render(source);
	gs_blend_state_pop();
	gs_texrender_end(m_textureRender);
}

void PLSSourceSnapshot::stageTexture()
{
	if (!m_textureRender || !m_stageSurface) {
		finish(false, {}, true);
		return;
	}
	gs_stage_texture(m_stageSurface, gs_texrender_get_texture(m_textureRender));
}

QImage PLSSourceSnapshot::copyImage()
{
	if (!m_stageSurface)
		return {};

	uint8_t *videoData = nullptr;
	uint32_t videoLineSize = 0;
	if (!gs_stagesurface_map(m_stageSurface, &videoData, &videoLineSize))
		return {};

	QImage image(m_width, m_height, QImage::Format_RGBX8888);
	const int imageLineSize = image.bytesPerLine();
	if (videoLineSize < uint32_t(imageLineSize)) {
		gs_stagesurface_unmap(m_stageSurface);
		return {};
	}
	for (uint32_t row = 0; row < m_height; ++row)
		std::memcpy(image.scanLine(int(row)), videoData + row * videoLineSize, imageLineSize);
	gs_stagesurface_unmap(m_stageSurface);
	return image;
}

void PLSSourceSnapshot::finish(bool ok, const QImage &image, bool inGraphicsContext)
{
	if (!m_registered.exchange(false))
		return;
	obs_remove_tick_callback(&PLSSourceSnapshot::tick, this);
	if (inGraphicsContext)
		destroyGraphicsObjects();
	else {
		obs_enter_graphics();
		destroyGraphicsObjects();
		obs_leave_graphics();
	}

	pls_async_call_mt(this, [this, ok, image]() { emit completed(ok, image); });
}

void PLSSourceSnapshot::destroyGraphicsObjects()
{
	gs_stagesurface_destroy(m_stageSurface);
	gs_texrender_destroy(m_textureRender);
	m_stageSurface = nullptr;
	m_textureRender = nullptr;
}
