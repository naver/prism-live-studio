/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "obs.h"
#include "media-info.h"
#include "media-info-log.h"

#include <libswscale/swscale.h>
#include <util/threading.h>
#include <util/platform.h>
#include <libavutil/imgutils.h>

/* liblog.h is C++-only; route these calls through the C-compatible bridge. */
#define PLS_INFO(module_name, format, ...) media_info_log(MEDIA_INFO_LOG_INFO, module_name, __FILE__, __LINE__, format, ##__VA_ARGS__)
#define PLS_WARN(module_name, format, ...) media_info_log(MEDIA_INFO_LOG_WARN, module_name, __FILE__, __LINE__, format, ##__VA_ARGS__)
#define PLS_DEBUG(module_name, format, ...) media_info_log(MEDIA_INFO_LOG_DEBUG, module_name, __FILE__, __LINE__, format, ##__VA_ARGS__)

#include <limits.h>

#define FFMPEG_OPEN_TIMEOUT_NS 1000000000 // opening timeout
#define ID3V2_HEADER_SIZE 10
#define ID3v2_DEFAULT_MAGIC "ID3"
#define USING_FFMPEG 1

#define SAFE_FREE_STRING(STR_PTR)                \
	{                                        \
		if (*STR_PTR) {                  \
			bfree((void *)*STR_PTR); \
			*STR_PTR = NULL;         \
		}                                \
	}

#if LIBAVCODEC_VERSION_MAJOR >= 58
#define CODEC_FLAG_GLOBAL_H AV_CODEC_FLAG_GLOBAL_HEADER
#else
#define CODEC_FLAG_GLOBAL_H CODEC_FLAG_GLOBAL_HEADER
#endif


static int interrupt_callback(void *data)
{
	media_info_t *mi = data;

	uint64_t ts = os_gettime_ns();
	pthread_mutex_lock(&mi->mutex);
	if (mi->open_ts > 0 && (ts - mi->open_ts) > FFMPEG_OPEN_TIMEOUT_NS) {
		pthread_mutex_unlock(&mi->mutex);
		PLS_INFO("prism-bkg-template", "[media-info] FFmpeg interrupt for opening.");
		return true;
	}

	if (mi->io_open_ts > 0 && (ts - mi->io_open_ts) > FFMPEG_OPEN_TIMEOUT_NS) {
		pthread_mutex_unlock(&mi->mutex);
		PLS_INFO("prism-bkg-template", "[media-info] FFmpeg interrupt for avio opening.");
		return true;
	}

	if (mi->abort) {
		pthread_mutex_unlock(&mi->mutex);
		PLS_WARN("prism-bkg-template", "[media-info] FFmpeg interrupt (due to abort) for opening.");
		return true;
	}

	pthread_mutex_unlock(&mi->mutex);

	return false;
}

static bool mi_open_internal(media_info_t *mi)
{
	if (!mi || !mi->path)
		return false;

	mi->fmt = avformat_alloc_context();
	if (!mi->fmt) {
		PLS_WARN("prism-bkg-template", "[media-info] Failed to allocate avformat context");
		return false;
	}

	AVDictionary *opts = NULL;
	av_dict_set(&opts, "http_persistent", "0", 0);
	av_dict_set(&opts, "reconnect", "1", 0);
	av_dict_set(&opts, "stimeout", "3000000", 0);

	mi->fmt->interrupt_callback.callback = interrupt_callback;
	mi->fmt->interrupt_callback.opaque = mi;

	pthread_mutex_lock(&mi->mutex);
	mi->open_ts = os_gettime_ns();
	pthread_mutex_unlock(&mi->mutex);

	PLS_DEBUG("prism-bkg-template", "[media-info] %s opening media.", mi->open_mode == MI_OPEN_DEFER ? "Defer" : "Directly");
	int ret = avformat_open_input(&mi->fmt, mi->path, NULL, opts ? &opts : NULL);
	pthread_mutex_lock(&mi->mutex);
	mi->open_ts = 0;
	pthread_mutex_unlock(&mi->mutex);
	av_dict_free(&opts);

	if (ret < 0) {
		PLS_WARN("prism-bkg-template", "[media-info] Failed to open media: [%d] '%s'", ret, av_err2str(ret));
		return false;
	}

	ret = avformat_find_stream_info(mi->fmt, NULL);
	if (ret < 0) {
		PLS_WARN("prism-bkg-template", "[media-info] Failed to find stream info: [%d] '%s'", ret, av_err2str(ret));
		return false;
	}

	mi->video_index = av_find_best_stream(mi->fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
	mi->audio_index = av_find_best_stream(mi->fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
	mi->opened = true;

	return true;
}

static bool check_defer_open(media_info_t *mi)
{
	if (mi->open_mode == MI_OPEN_DEFER && !mi->opened && !mi_open_internal(mi)) {
		mi_free(mi);
		return false;
	}
	return true;
}

static long long get_duration_ms(media_info_t *mi)
{
	if (!mi || !mi->fmt)
		return 0;

	if (mi->fmt->duration != AV_NOPTS_VALUE)
		return mi->fmt->duration / INT64_C(1000);
	else {
		PLS_WARN("prism-bkg-template", "[media-info] Invalid duration.");
		return AV_NOPTS_VALUE;
	}
}

static long long estimate_frame_count(media_info_t *mi)
{
	if (!mi || !mi->fmt)
		return 0;

	int ret = av_find_best_stream(mi->fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
	if (ret < 0) {
		PLS_INFO("prism-bkg-template", "[media-info] No video stream: [%d] '%s'", ret, av_err2str(ret));
		return 0;
	}

	AVStream *stream = mi->fmt->streams[ret];

	if (stream->nb_frames > 0)
		return stream->nb_frames;
	else if (stream->avg_frame_rate.den && mi->fmt->duration != AV_NOPTS_VALUE) {
		return (int64_t)ceil((double)mi->fmt->duration / (double)AV_TIME_BASE *
				     (double)stream->avg_frame_rate.num / (double)stream->avg_frame_rate.den);
	} else
		return 0;
}

static long long get_resolution(media_info_t *mi, const char *key)
{
	if (!mi || !mi->fmt || mi->video_index < 0)
		return 0;

	if (0 == strcmp(key, "width"))
		return mi->fmt->streams[mi->video_index]->codecpar->width;
	else if (0 == strcmp(key, "height"))
		return mi->fmt->streams[mi->video_index]->codecpar->height;

	return 0;
}

static long long get_audio_format(const media_info_t *mi)
{
	if (!mi || !mi->fmt || mi->audio_index < 0)
		return -1;

	return mi->fmt->streams[mi->audio_index]->codecpar->format;
}

static long long get_video_format(const media_info_t *mi)
{
	if (!mi || !mi->fmt || mi->video_index < 0)
		return -1;

	return mi->fmt->streams[mi->video_index]->codecpar->format;
}

static enum AVCodecID get_codec_id(media_info_t *mi, bool video)
{
	if (!mi || !mi->fmt)
		return AV_CODEC_ID_NONE;

	if (video) {
		if (mi->video_index < 0) {
			return AV_CODEC_ID_NONE;
		} else {
			return mi->fmt->streams[mi->video_index]->codecpar->codec_id;
		}
	} else {
		if (mi->audio_index < 0) {
			return AV_CODEC_ID_NONE;
		} else {
			return mi->fmt->streams[mi->audio_index]->codecpar->codec_id;
		}
	}
}

static bool mi_try_init_decoder(media_info_t *mi, enum AVMediaType type)
{
	enum AVCodecID id;
	AVStream *stream;
	const AVCodec *codec;
	AVCodecContext *c;
	int ret;

	ret = av_find_best_stream(mi->fmt, type, -1, -1, NULL, 0);
	if (ret < 0) {
		PLS_INFO("prism-bkg-template", "[media-info] No %s stream.", av_get_media_type_string(type));
		return false;
	}

	stream = mi->fmt->streams[ret];
	id = stream->codecpar->codec_id;
	codec = avcodec_find_decoder(id);
	if (!codec) {
		PLS_WARN("prism-bkg-template", "[media-info] Failed to find %s codec", av_get_media_type_string(type));
		return false;
	}

	c = avcodec_alloc_context3(codec);
	if (!c) {
		PLS_WARN("prism-bkg-template", "[media-info] Failed to allocate context for %s", av_get_media_type_string(type));
		return false;
	}

	ret = avcodec_parameters_to_context(c, stream->codecpar);
	if (ret < 0)
		goto fail;

	if (c->thread_count == 1 && c->codec_id != AV_CODEC_ID_PNG && c->codec_id != AV_CODEC_ID_TIFF &&
	    c->codec_id != AV_CODEC_ID_JPEG2000 && c->codec_id != AV_CODEC_ID_MPEG4 && c->codec_id != AV_CODEC_ID_WEBP)
		c->thread_count = 0;

	ret = avcodec_open2(c, codec, NULL);
	if (ret < 0)
		PLS_WARN("prism-bkg-template", "[media-info] Failed to open %s decoder: %s", av_get_media_type_string(type), av_err2str(ret));
fail:
	avcodec_free_context(&c);
	return ret < 0 ? false : true;
}

static bool mi_try_decoder(media_info_t *mi)
{
	bool has_video, has_audio;
	has_video = mi_try_init_decoder(mi, AVMEDIA_TYPE_VIDEO);
	has_audio = mi_try_init_decoder(mi, AVMEDIA_TYPE_AUDIO);
	return has_audio || has_video;
}

bool mi_open(media_info_t *mi, const char *path, enum mi_open_mode mode)
{
	if (!mi || !path) {
		PLS_WARN("prism-bkg-template", "[media-info] Null pointer: mi %p", mi);
		return false;
	}

	memset(mi, 0, sizeof(media_info_t));
	pthread_mutex_init_value(&mi->mutex);
	if (pthread_mutex_init(&mi->mutex, NULL) != 0) {
		PLS_WARN("prism-bkg-template", "[media-info] Failed to initialize mutex");
		return false;
	}

	mi->path = path ? bstrdup(path) : NULL;
	mi->open_mode = mode;
	if (mode & MI_OPEN_DIRECTLY && !mi_open_internal(mi))
		goto fail;

	if (mode & MI_OPEN_TRY_DECODER && !mi_try_decoder(mi))
		goto fail;

	return true;
fail:
	mi_free(mi);
	return false;
}

void mi_free(media_info_t *mi)
{
	if (!mi)
		return;

	pthread_mutex_lock(&mi->mutex);
	mi->abort = true;
	pthread_mutex_unlock(&mi->mutex);

	SAFE_FREE_STRING(&mi->path);
	SAFE_FREE_STRING(&mi->metadata.artist);
	SAFE_FREE_STRING(&mi->metadata.title);
	SAFE_FREE_STRING(&mi->metadata.album);

	if (mi->id3v2.data) {
		free(mi->id3v2.data);
		mi->id3v2.data = NULL;
	}

	if (mi->cover.data) {
		av_freep(&mi->cover.data);
	}

	if (mi->first_frame.data) {
		av_freep(&mi->first_frame.data);
	}

	avformat_close_input(&mi->fmt);
	if (mi->codec_ctx)
		avcodec_free_context(&mi->codec_ctx);

	pthread_mutex_destroy(&mi->mutex);
	memset(mi, 0, sizeof(media_info_t));
	pthread_mutex_init_value(&mi->mutex);
}

long long mi_get_int(media_info_t *mi, const char *key)
{
	if (!mi || !key)
		return 0;

	if (!check_defer_open(mi))
		return 0;

	if (0 == strcmp(key, "duration"))
		return get_duration_ms(mi);
	else if (0 == strcmp(key, "width") || 0 == strcmp(key, "height"))
		return get_resolution(mi, key);
	else if (0 == strcmp(key, "frame_count"))
		return estimate_frame_count(mi);
	else if (0 == strcmp(key, "vcodec_id"))
		return get_codec_id(mi, true);
	else if (0 == strcmp(key, "acodec_id"))
		return get_codec_id(mi, false);
	else if (0 == strcmp(key, "audio_format"))
		return get_audio_format(mi);
	else if (0 == strcmp(key, "video_format"))
		return get_video_format(mi);

	// other options could be added here

	return 0;
}

static bool init_decoder(media_info_t *mi, int stream_index)
{
	AVStream *stream = mi->fmt->streams[stream_index];

	enum AVCodecID id = stream->codecpar->codec_id;
	const AVCodec *codec = NULL;
	if (id == AV_CODEC_ID_VP8 || id == AV_CODEC_ID_VP9) {
		AVDictionaryEntry *tag = NULL;
		tag = av_dict_get(stream->metadata, "alpha_mode", tag, AV_DICT_IGNORE_SUFFIX);

		if (tag && strcmp(tag->value, "1") == 0) {
			const char *codec_str = (id == AV_CODEC_ID_VP8) ? "libvpx" : "libvpx-vp9";
			codec = avcodec_find_decoder_by_name(codec_str);
		}
	}

	if (!codec)
		codec = avcodec_find_decoder(id);

	if (!codec) {
		PLS_WARN("prism-bkg-template", "[media-info] Failed to find codec for cover");
		return false;
	}

	AVCodecContext *ctx = avcodec_alloc_context3(codec);
	if (!ctx) {
		PLS_WARN("prism-bkg-template", "[media-info] Failed to allocate context");
		return false;
	}

	int ret = avcodec_parameters_to_context(ctx, stream->codecpar);
	if (ret < 0) {
		PLS_WARN("prism-bkg-template", "[media-info] Failed to pass parameters to context: %d, '%s'", ret, av_err2str(ret));
		goto fail;
	}

	AVDictionary *opts = NULL;
	av_dict_set(&opts, "threads", "1", 0);
	ret = avcodec_open2(ctx, codec, &opts);
	av_dict_free(&opts);
	if (ret < 0) {
		PLS_WARN("prism-bkg-template", "[media-info] Failed to open codec context: %d, '%s'", ret, av_err2str(ret));
		goto fail;
	}

	mi->codec_ctx = ctx;
	return true;
fail:
	avcodec_free_context(&ctx);
	avcodec_free_context(&mi->codec_ctx);
	return false;
}

static bool convert_to_rgba(media_info_t *mi, AVFrame *frame, char **out, int *out_size)
{
	UNUSED_PARAMETER(mi);

	uint8_t *buffer[MAX_AV_PLANES] = {0};
	int linesizes[MAX_AV_PLANES] = {0};

	int ret = av_image_alloc(buffer, linesizes, frame->width, frame->height, AV_PIX_FMT_RGBA, 32);
	if (ret < 0) {
		PLS_WARN("prism-bkg-template", "[media-info] Failed to allocate image buffer: %d, '%s'", ret, av_err2str(ret));
		return false;
	}

	int size = ret;

	if (frame->format != AV_PIX_FMT_RGBA) {
		struct SwsContext *swsctx = sws_getContext(frame->width, frame->height, frame->format, frame->width,
							   frame->height, AV_PIX_FMT_RGBA, SWS_POINT, NULL, NULL, NULL);
		if (!swsctx) {
			PLS_WARN("prism-bkg-template", "[media-info] Failed to create scale context: %d, '%s'", ret, av_err2str(ret));
			goto fail;
		}

		ret = sws_scale(swsctx, (const uint8_t *const *)frame->data, frame->linesize, 0, frame->height, buffer,
				linesizes);
		sws_freeContext(swsctx);
		swsctx = NULL;
		if (ret < 0) {
			PLS_WARN("prism-bkg-template", "[media-info] Failed to create scale context: %d, '%s'", ret, av_err2str(ret));
			goto fail;
		}

		const size_t linesize = (size_t)frame->width * 4;
		const size_t computed_size = (size_t)frame->height * (size_t)frame->width * 4;
		if (computed_size > (size_t)INT_MAX) {
			PLS_WARN("prism-bkg-template", "[media-info] Frame too large to convert: width=%d, height=%d", frame->width, frame->height);
			goto fail;
		}
		*out_size = (int)computed_size;
		*out = av_malloc(frame->height * linesize);
		if (!(*out)) {
			PLS_WARN("prism-bkg-template", "[media-info] Failed to allocate a memory block size: %d. width: %d, height: %d",
			     *out_size, frame->width, frame->height);
			goto fail;
		}
		const uint8_t *src = buffer[0];
		uint8_t *dst = (uint8_t *)*out;

		if (linesize != (size_t)linesizes[0]) {
			for (size_t y = 0; y < (size_t)frame->height; y++) {
				memcpy(dst, src, linesize);
				dst += linesize;
				src += linesizes[0];
			}
		} else {
			memcpy(dst, src, linesize * frame->height);
		}
		av_freep(&buffer);
		return true;

	} else {
		ret = av_image_copy_to_buffer(buffer[0], size, (const uint8_t *const *)frame->data,
					      (const int *)frame->linesize, frame->format, frame->width, frame->height,
					      1);
		if (ret < 0) {
			PLS_WARN("prism-bkg-template", "[media-info] Cannot copy image to buffer: %d, '%s'", ret, av_err2str(ret));
			goto fail;
		}
	}

	*out = (char *)buffer[0];
	*out_size = size;

	return true;
fail:
	av_freep(&buffer);
	return false;
}

static bool decode_video(media_info_t *mi, int stream_index, struct mi_video_frame *out)
{
	AVPacket *packet;
	packet = av_packet_alloc();
	if (!packet) {
		PLS_WARN("prism-bkg-template", "[media-info] Failed to allocate packet");
		return false;
	}

	AVFrame *frame = av_frame_alloc();
	if (!frame) {
		PLS_WARN("prism-bkg-template", "[media-info] Failed to allocate cover frame");
		av_packet_free(&packet);
		return false;
	}
	bool got_frame = 0;
	bool eof = false;
	while (!got_frame) {
		int ret = 0;
		if (!eof) {
			// Unref the previous iteration's packet data (no-op on an empty/first packet)
			// before reading the next one; otherwise every skipped non-target-stream
			// packet in this loop stays referenced until the whole decode finishes.
			av_packet_unref(packet);
			ret = av_read_frame(mi->fmt, packet);
			if (ret < 0) {
				if (ret == AVERROR_EOF) {
					eof = true;
					/* flush the decoder */
					packet->data = NULL;
					packet->size = 0;
					packet->stream_index = stream_index;
				} else {
					PLS_WARN("prism-bkg-template", "[media-info] Failed to read image frame: %d, '%s'", ret,
					     av_err2str(ret));
					goto fail;
				}
			}
		}

		if (packet->stream_index == stream_index) {
			avcodec_send_packet(mi->codec_ctx, packet);
			ret = avcodec_receive_frame(mi->codec_ctx, frame);
			if (ret < 0) {
				if (ret != AVERROR(EAGAIN)) {
					PLS_WARN("prism-bkg-template", "[media-info] Failed to decode frame: %d, '%s'", ret,
					     av_err2str(ret));
					goto fail;
				} else if (eof) {
					PLS_WARN("prism-bkg-template", "[media-info] Cannot decode one frame before EOF.");
					goto fail;
				}

				continue;
			} else {
				got_frame = 1;
			}
		}
	}

	if (out->data)
		av_freep(&out->data);
	memset(out, 0, sizeof(*out));

	bool ret = convert_to_rgba(mi, frame, &out->data, &out->size);
	out->width = frame->width;
	out->height = frame->height;
	out->format = AV_PIX_FMT_RGBA;

fail:
	av_packet_unref(packet);
	av_packet_free(&packet);
	av_frame_free(&frame);
	if (got_frame && ret == true) {
		return true;
	} else {
		return false;
	}
}

static mi_obj get_first_frame(media_info_t *mi)
{
	if (mi->video_index < 0)
		return NULL;

	for (unsigned int i = 0; i < mi->fmt->nb_streams; ++i) {
		if (i == (unsigned int)mi->video_index)
			mi->fmt->streams[i]->discard = AVDISCARD_DEFAULT;
		else
			mi->fmt->streams[i]->discard = AVDISCARD_ALL;
	}

	if (!init_decoder(mi, mi->video_index))
		return NULL;

	bool ret = decode_video(mi, mi->video_index, &mi->first_frame);

	if (mi->codec_ctx)
		avcodec_free_context(&mi->codec_ctx);

	return ret ? &mi->first_frame : NULL;
}

mi_obj mi_get_obj(media_info_t *mi, const char *key)
{
	if (!mi || !key)
		return NULL;

	if (!check_defer_open(mi))
		return NULL;

	if (0 == strcmp(key, "first_frame_obj"))
		return get_first_frame(mi);

	return NULL;
}

