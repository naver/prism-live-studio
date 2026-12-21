/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <QJsonObject>
#include <QString>

#include <limits>

// Local JSON helper: JSON_getInt(obj, key) reads obj["key"] as int.
inline int sceneTemplateJsonInt(const QJsonObject &jsonObj, const QString &key)
{
	const auto value = jsonObj.value(key);
	if (value.isDouble())
		return value.toInt();

	bool ok = false;
	const int result = value.toString().toInt(&ok);
	return ok ? result : std::numeric_limits<int>::max();
}

#define JSON_getInt(jsonObj, key) sceneTemplateJsonInt(jsonObj, QStringLiteral(#key))

inline bool shouldPreserveCurrentSceneTemplateSnapshot(bool currentSnapshotComplete, bool scannedSnapshotComplete)
{
	return currentSnapshotComplete && !scannedSnapshotComplete;
}

// ── OBS standard source type IDs ─────────────────────────────────────────────
inline constexpr const char *SCENE_SOURCE_ID = "scene";
inline constexpr const char *GROUP_SOURCE_ID = "group";
inline constexpr const char *IMAGE_SOURCE_ID = "image_source";
inline constexpr const char *MEDIA_SOURCE_ID = "ffmpeg_source";
inline constexpr const char *GDIP_TEXT_SOURCE_ID_V2 = "text_gdiplus_v2";
inline constexpr const char *BROWSER_SOURCE_ID = "browser_source";
inline constexpr const char *COLOR_SOURCE_ID_V3 = "color_source_v3";
inline constexpr const char *SLIDESHOW_SOURCE_ID = "slideshow";
inline constexpr const char *VLC_SOURCE_ID = "vlc_source";
inline constexpr const char *WINDOW_SOURCE_ID = "window_capture";
inline constexpr const char *OBS_MACOS_SCREEN_CAPTURE_SOURCE_ID = "screen_capture";
inline constexpr const char *OBS_INPUT_SPOUT_CAPTURE_ID = "spout_capture";
inline constexpr const char *OBS_APP_AUDIO_CAPTURE_ID = "wasapi_process_output_capture";

#if defined(_WIN32)
inline constexpr const char *OBS_DSHOW_SOURCE_ID = "dshow_input";
inline constexpr const char *GAME_SOURCE_ID = "game_capture";
inline constexpr const char *AUDIO_INPUT_SOURCE_ID = "wasapi_input_capture";
inline constexpr const char *AUDIO_OUTPUT_SOURCE_ID = "wasapi_output_capture";
inline constexpr const char *AUDIO_OUTPUT_SOURCE_ID_V2 = "wasapi_output_capture";
inline constexpr const char *PRISM_MONITOR_SOURCE_ID = "monitor_capture";
#else
inline constexpr const char *OBS_DSHOW_SOURCE_ID = "av_capture_input";
inline constexpr const char *GAME_SOURCE_ID = "syphon-input";
inline constexpr const char *AUDIO_INPUT_SOURCE_ID = "coreaudio_input_capture";
inline constexpr const char *AUDIO_OUTPUT_SOURCE_ID = "coreaudio_output_capture";
inline constexpr const char *AUDIO_OUTPUT_SOURCE_ID_V2 = "sck_audio_capture";
inline constexpr const char *PRISM_MONITOR_SOURCE_ID = "display_capture";
#endif

// ── PRISM-specific source type IDs ──────────────────────────────────────────
// These sources may not be registered in standalone OBS; checkSourceRegistered()
// will return false for them and the install will report SourceNotRegistered.
inline constexpr const char *PRISM_REGION_SOURCE_ID = "prism_region_source";
inline constexpr const char *PRISM_STICKER_SOURCE_ID = "prism_sticker_reaction";
inline constexpr const char *PRISM_LOCAL_STICKER_SOURCE_ID = "prism_sticker_source";
inline constexpr const char *BGM_SOURCE_ID = "prism_bgm_source";
inline constexpr const char *PRISM_SPECTRALIZER_SOURCE_ID = "prism_audio_visualizer_source";
inline constexpr const char *PRISM_BACKGROUND_TEMPLATE_SOURCE_ID = "prism_background_template_source";
inline constexpr const char *PRISM_TIMER_SOURCE_ID = "prism_timer_source";
