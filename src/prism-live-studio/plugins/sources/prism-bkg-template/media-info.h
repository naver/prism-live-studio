/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once
#ifdef __cplusplus
extern "C" {
#endif

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4244)
#pragma warning(disable : 4204)
#endif

#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <util/threading.h>

/*
 * Trimmed port of obs-studio libobs/pls/media-info (PRISM). Keeps only the
 * first-frame + resolution decode path used by the background-template import;
 * the original audio metadata / id3v2 / cover-art / remux features are dropped.
 * The retained decode functions are byte-identical to the upstream source.
 */

enum mi_open_mode {
	MI_OPEN_DIRECTLY = 1,
	MI_OPEN_DEFER = 2,
	MI_OPEN_TRY_DECODER = 4,
};

/** ---------- defines for packed information object ---------- */
typedef void *mi_obj;

/** id3v2 for mp3 */
typedef struct mi_id3v2 {
	char *data; // header + body
	int size;
} mi_id3v2_t;

/** audio metadata */
typedef struct mi_metadata {
	char *title;
	char *artist;
	char *album;
} mi_metadata_t;

/** decoded video frame (also used for audio cover) */
typedef struct mi_video_frame {
	char *data;
	int size;
	int width;
	int height;
	enum AVPixelFormat format;
} mi_cover_t, mi_frame_t;

/** ---------- define of the main struct for media info ---------- */
typedef struct media_info {
	enum mi_open_mode open_mode;
	bool opened;
	AVFormatContext *fmt;
	AVCodecContext *codec_ctx;
	pthread_mutex_t mutex;
	const char *path;
	int64_t open_ts;
	int64_t io_open_ts;
	bool abort;
	bool has_cover;
	int cover_index;
	int video_index;
	int audio_index;
	mi_cover_t cover;
	mi_frame_t first_frame;
	mi_metadata_t metadata;
	mi_id3v2_t id3v2;
	bool id3v2_ready;
} media_info_t;

/** open a media, return true if open succeed, false otherwise. */
bool mi_open(media_info_t *mi, const char *path, enum mi_open_mode mode);

/** free the opened media */
void mi_free(media_info_t *mi);

/** get property in format of int64_t (width / height / frame_count / duration) */
long long mi_get_int(media_info_t *mi, const char *key);

/** get property in format of packed information object ("first_frame_obj") */
mi_obj mi_get_obj(media_info_t *mi, const char *key);

#ifdef __cplusplus
}
#endif
