/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "timer-display.hpp"

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <obs.hpp>
#include <util/platform.h>

#include <QTime>
#include <array>
#include <atomic>
#include <mutex>
#include <utility>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("prism-timer-source", "en-US")

namespace {

constexpr const char *styleKey = "template_list";
constexpr const char *modeKey = "timer_type";
constexpr const char *fontKey = "font_famliy"; // Spelling in saved scenes
#ifdef Q_OS_MACOS
constexpr const char *defaultFont = "Apple SD Gothic Neo";
#else
constexpr const char *defaultFont = "Segoe UI";
#endif
constexpr const char *hours = "checkbox_hms_hour";
constexpr const char *minutes = "checkbox_hms_min";
constexpr const char *seconds = "checkbox_hms_second";
constexpr const char *digitalMinutes = "checkbox_ms_min";
constexpr const char *digitalSeconds = "checkbox_ms_second";
constexpr const char *countdownSeconds = "checkbox_s_second";
constexpr const char *captions[] = {"text_current", "text_stream", "text_start", "text_stopwatch"};
constexpr const char *captionLabels[] = {"timer.current.type.text", "timer.stream.type.text", "timer.timer.type.text.start", "timer.stopwatch.type.text"};
constexpr const char *modeLabels[] = {"timer.type.current.time", "timer.type.live.time", "timer.type.timer.time", "timer.type.stopwatch.time"};
constexpr const char *primaryLabels[] = {"timer.btn.start", "timer.btn.pause", "timer.btn.restart", "timer.btn.stop"};
constexpr const char *paletteKeys[] = {"list_corlors", "list_corlors_4", "list_corlors_6"};
constexpr std::array<std::array<const char *, 13>, 3> palettes{{
	{"#06f7d8", "#01a5f7", "#3c5fff", "#6fd96f", "#ff4d4d", "#f61365", "#fc40ac", "#db06f6", "#6940fc", "#293f70", "#009991", "#000000", "#ffffff"},
	{"#f662a5", "#df83cf", "#4e7cd4", "#7afca5", "#06f7d8", "#01a5f7", "#3c5fff", "#f61365", "#fc40ac", "#db06f6", "#6940fc", "#000000", "#ffffff"},
	{"#06f7d8", "#01a5f7", "#3c5fff", "#6fd96f", "#fef13d", "#eda936", "#ff4d4d", "#f61365", "#fc40ac", "#db06f6", "#6940fc", "#000000", "#ffffff"},
}};

struct TimerSource {
	obs_source_t *source;
	std::mutex mutex;
	TimerRuntime runtime;
	TimerDisplay display;
	bool dirty = true;
	bool refreshControls = false;
	std::int64_t lastSecond = -1;
	gs_texture_t *texture = nullptr;
	obs_hotkey_id primary = OBS_INVALID_HOTKEY_ID;
	obs_hotkey_id secondary = OBS_INVALID_HOTKEY_ID;
};

std::atomic<std::int64_t> streamStartedMs{0};

std::int64_t nowMs()
{
	return static_cast<std::int64_t>(os_gettime_ns() / 1000000);
}

void frontendEvent(obs_frontend_event event, void *)
{
	if (event == OBS_FRONTEND_EVENT_STREAMING_STARTED) {
		streamStartedMs.store(nowMs());
	} else if (event == OBS_FRONTEND_EVENT_STREAMING_STOPPED) {
		streamStartedMs.store(0);
	}
}

int setting(obs_data_t *data, const char *key, int maximum)
{
	return static_cast<int>(std::clamp<long long>(obs_data_get_int(data, key), 0, maximum));
}

TimerTemplate readStyle(obs_data_t *data)
{
	return static_cast<TimerTemplate>(setting(data, styleKey, 5));
}

TimerMode readMode(obs_data_t *data, TimerTemplate style)
{
	if (style == TimerTemplate::Seconds || style == TimerTemplate::Digital)
		return TimerMode::Countdown;
	return static_cast<TimerMode>(setting(data, modeKey, 3));
}

int readDuration(obs_data_t *data, TimerTemplate style)
{
	const bool digital = style == TimerTemplate::Digital;
	const bool shortForm = style == TimerTemplate::Seconds;
	const char *m = digital ? digitalMinutes : minutes;
	const char *s = shortForm ? countdownSeconds : digital ? digitalSeconds : seconds;
	// Some scene versions only saved the total. Populate the fields that the properties panel edits.
	if (obs_data_has_user_value(data, "timer_all_seconds") && !obs_data_has_user_value(data, s) && (shortForm || !obs_data_has_user_value(data, m)) &&
	    (shortForm || digital || !obs_data_has_user_value(data, hours))) {
		const int total = setting(data, "timer_all_seconds", shortForm ? 999 : digital ? 3599 : 359999);
		obs_data_set_int(data, s, shortForm ? total : total % 60);
		if (!shortForm)
			obs_data_set_int(data, m, total / 60 % 60);
		if (!shortForm && !digital)
			obs_data_set_int(data, hours, total / 3600);
	}
	if (shortForm)
		return setting(data, s, 999);
	return (digital ? 0 : setting(data, hours, 99) * 3600) + setting(data, m, 59) * 60 + setting(data, s, 59);
}

int paletteGroup(TimerTemplate style)
{
	if (style == TimerTemplate::Seconds)
		return 2;
	return style == TimerTemplate::Round || style == TimerTemplate::Flip ? 0 : 1;
}

QColor colorFromObs(long long value)
{
	return QColor(value & 255, (value >> 8) & 255, (value >> 16) & 255);
}

TimerDisplay readDisplay(obs_data_t *data, TimerTemplate style, TimerMode mode)
{
	TimerDisplay display;
	display.style = style;
	display.opacity = setting(data, "opacity_bar", 100) / 100.0;
	display.caption = QString::fromUtf8(obs_data_get_string(data, captions[static_cast<int>(mode)]));
	display.endCaption = QString::fromUtf8(obs_data_get_string(data, "text_stop"));
	OBSDataAutoRelease font = obs_data_get_obj(data, fontKey);
	if (font) {
		const char *legacyFamily = obs_data_get_string(font, "font-family");
		const bool bold = qstrcmp(obs_data_get_string(font, "font-weight"), "Bold") == 0;
		obs_data_set_default_string(font, "face", *legacyFamily ? legacyFamily : defaultFont);
		obs_data_set_default_int(font, "flags", bold ? OBS_FONT_BOLD : 0);
		obs_data_set_default_int(font, "size", 48);
		const char *family = obs_data_get_string(font, "face");
		const auto flags = obs_data_get_int(font, "flags");
		display.font.setFamily(QString::fromUtf8(family));
		display.font.setBold((flags & OBS_FONT_BOLD) != 0);
		display.font.setItalic((flags & OBS_FONT_ITALIC) != 0);
		display.font.setUnderline((flags & OBS_FONT_UNDERLINE) != 0);
		display.font.setStrikeOut((flags & OBS_FONT_STRIKEOUT) != 0);
		display.font.setPointSize(std::max(1, setting(font, "size", 500)));
	}
	OBSDataAutoRelease background = obs_data_get_obj(data, "bg_color");
	if (background) {
		obs_data_set_default_bool(data, "background_enabled", obs_data_get_bool(background, "is_enable"));
		obs_data_set_default_int(data, "background_color", obs_data_get_int(background, "color_val"));
	}
	if (style == TimerTemplate::Basic) {
		display.foreground = colorFromObs(obs_data_get_int(data, "font_color"));
		if (obs_data_get_bool(data, "background_enabled"))
			display.background = colorFromObs(obs_data_get_int(data, "background_color"));
	} else {
		const int group = paletteGroup(style);
		const QColor accent = QColor::fromString(QString::fromLatin1(palettes[group][setting(data, paletteKeys[group], 12)]));
		const QColor contrast = accent.lightness() > 175 ? Qt::black : Qt::white;
		if (style == TimerTemplate::Round || style == TimerTemplate::Message) {
			display.background = accent;
			display.foreground = contrast;
		} else {
			display.foreground = accent;
			if (style != TimerTemplate::Seconds)
				display.background = contrast;
		}
	}
	return display;
}

void defaults(obs_data_t *data)
{
	obs_data_set_default_int(data, minutes, 1);
	obs_data_set_default_int(data, digitalMinutes, 1);
	obs_data_set_default_int(data, countdownSeconds, 60);
	obs_data_set_default_int(data, "timer_all_seconds", 60);
	obs_data_set_default_int(data, "opacity_bar", 100);
	obs_data_set_default_int(data, "font_color", 0xffffffff);
	obs_data_set_default_int(data, paletteKeys[0], 2);
	obs_data_set_default_int(data, paletteKeys[1], 1);
	obs_data_set_default_int(data, paletteKeys[2], 5);
	for (size_t i = 0; i < std::size(captions); ++i)
		obs_data_set_default_string(data, captions[i], obs_module_text(captionLabels[i]));
	obs_data_set_default_string(data, "text_stop", obs_module_text("timer.timer.type.text.stop"));
	OBSDataAutoRelease font = obs_data_create();
	obs_data_set_string(font, "font-family", defaultFont);
	obs_data_set_string(font, "font-weight", "Bold");
	obs_data_set_int(font, "size", 48);
	obs_data_set_default_obj(data, fontKey, font);
}

void update(void *ptr, obs_data_t *data)
{
	auto *timer = static_cast<TimerSource *>(ptr);
	const TimerTemplate style = readStyle(data);
	const TimerMode mode = readMode(data, style);
	const int duration = readDuration(data, style);
	obs_data_set_int(data, "timer_all_seconds", duration);
	auto display = readDisplay(data, style, mode);
	std::lock_guard lock(timer->mutex);
	if (mode != timer->runtime.mode || style != timer->runtime.style || duration != timer->runtime.duration)
		timer->refreshControls = true;
	timer->runtime.configure(mode, style, duration);
	timer->display = std::move(display);
	timer->dirty = true;
}

void runCommand(TimerSource *timer, bool primary)
{
	if (!timer)
		return;
	std::lock_guard lock(timer->mutex);
	timer->runtime.command(primary, nowMs());
	timer->dirty = true;
	timer->refreshControls = true;
}

void hotkey(void *ptr, obs_hotkey_id id, obs_hotkey_t *, bool pressed)
{
	auto *timer = static_cast<TimerSource *>(ptr);
	if (pressed)
		runCommand(timer, id == timer->primary);
}

void *create(obs_data_t *data, obs_source_t *source)
{
	auto *timer = new TimerSource{};
	timer->source = source;
	update(timer, data);
	timer->primary = obs_hotkey_register_source(source, "TimerSource.Start", obs_module_text("timer.btn.start"), hotkey, timer);
	timer->secondary = obs_hotkey_register_source(source, "TimerSource.Cancel", obs_module_text("timer.btn.cancel"), hotkey, timer);
	return timer;
}

void destroy(void *ptr)
{
	auto *timer = static_cast<TimerSource *>(ptr);
	obs_hotkey_unregister(timer->primary);
	obs_hotkey_unregister(timer->secondary);
	obs_enter_graphics();
	gs_texture_destroy(timer->texture);
	obs_leave_graphics();
	delete timer;
}

void tick(void *ptr, float)
{
	auto *timer = static_cast<TimerSource *>(ptr);
	const auto now = nowMs();
	TimerDisplay display;
	TimerRuntime runtime;
	std::int64_t value;
	bool refreshControls;
	{
		std::lock_guard lock(timer->mutex);
		const bool finished = timer->runtime.finishIfDue(now);
		refreshControls = std::exchange(timer->refreshControls, false) || finished;
		switch (timer->runtime.mode) {
		case TimerMode::Current:
			value = QTime::currentTime().msecsSinceStartOfDay() / 1000;
			break;
		case TimerMode::Stream: {
			const auto start = streamStartedMs.load();
			value = start > 0 ? std::max<std::int64_t>(0, now - start) / 1000 : 0;
			break;
		}
		default:
			value = timer->runtime.seconds(now);
			break;
		}
		if (!timer->dirty && !refreshControls && timer->lastSecond == value)
			return;
		timer->dirty = false;
		timer->lastSecond = value;
		display = timer->display;
		runtime = timer->runtime;
	}
	if (refreshControls)
		obs_source_update_properties(timer->source);
	const QImage image = display.paint(runtime.mode, runtime.state, value);
	const auto width = static_cast<uint32_t>(image.width());
	const auto height = static_cast<uint32_t>(image.height());
	obs_enter_graphics();
	if (timer->texture && (gs_texture_get_width(timer->texture) != width || gs_texture_get_height(timer->texture) != height)) {
		gs_texture_destroy(timer->texture);
		timer->texture = nullptr;
	}
	if (!timer->texture)
		timer->texture = gs_texture_create(width, height, GS_RGBA, 1, nullptr, GS_DYNAMIC);
	if (timer->texture)
		gs_texture_set_image(timer->texture, image.constBits(), static_cast<uint32_t>(image.bytesPerLine()), false);
	obs_leave_graphics();
}

void render(void *ptr, gs_effect_t *)
{
	auto *timer = static_cast<TimerSource *>(ptr);
	if (timer->texture) {
		gs_blend_state_push();
		gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
		obs_source_draw(timer->texture, 0, 0, 0, 0, false);
		gs_blend_state_pop();
	}
}

QSize dimensions(void *ptr)
{
	auto *timer = static_cast<TimerSource *>(ptr);
	std::lock_guard lock(timer->mutex);
	return timer->display.size(timer->runtime.mode);
}

bool visibility(obs_properties_t *props, obs_property_t *, obs_data_t *data)
{
	const TimerTemplate style = readStyle(data);
	const TimerMode mode = readMode(data, style);
	const bool countdown = mode == TimerMode::Countdown;
	const bool digital = style == TimerTemplate::Digital;
	const bool shortForm = style == TimerTemplate::Seconds;
	auto show = [props](const char *key, bool visible) { obs_property_set_visible(obs_properties_get(props, key), visible); };
	show(modeKey, !digital && !shortForm);
	for (const char *key : {hours, minutes, seconds})
		show(key, countdown && !digital && !shortForm);
	show(digitalMinutes, digital);
	show(digitalSeconds, digital);
	show(countdownSeconds, shortForm);
	show("primary", countdown || mode == TimerMode::Stopwatch);
	show("secondary", countdown || mode == TimerMode::Stopwatch);
	for (const char *key : {"font_color", "background_enabled", "background_color"})
		show(key, style == TimerTemplate::Basic);
	for (int i = 0; i < static_cast<int>(std::size(paletteKeys)); ++i)
		show(paletteKeys[i], style != TimerTemplate::Basic && i == paletteGroup(style));
	for (int i = 0; i < static_cast<int>(std::size(captions)); ++i)
		show(captions[i], style == TimerTemplate::Message && i == static_cast<int>(mode));
	show("text_stop", style == TimerTemplate::Message && countdown);
	return true;
}

bool button(obs_properties_t *, obs_property_t *prop, void *ptr)
{
	runCommand(static_cast<TimerSource *>(ptr), qstrcmp(obs_property_name(prop), "primary") == 0);
	return false;
}

obs_properties_t *properties(void *ptr)
{
	auto *props = obs_properties_create();
	auto list = [props](const char *key, const char *label) { return obs_properties_add_list(props, key, obs_module_text(label), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT); };
	auto *styles = list(styleKey, "timer.select.template");
	for (int i = 0; i < 6; ++i) {
		const auto name = QString::fromUtf8(obs_module_text("timer.template")).arg(i + 1).toUtf8();
		obs_property_list_add_int(styles, name.constData(), i);
	}
	auto *modes = list(modeKey, "timer.clock.type");
	for (int i = 0; i < static_cast<int>(std::size(modeLabels)); ++i)
		obs_property_list_add_int(modes, obs_module_text(modeLabels[i]), i);
	obs_property_set_modified_callback(styles, visibility);
	obs_property_set_modified_callback(modes, visibility);
	obs_properties_add_int(props, hours, obs_module_text("timer.h"), 0, 99, 1);
	obs_properties_add_int(props, minutes, obs_module_text("timer.m"), 0, 59, 1);
	obs_properties_add_int(props, seconds, obs_module_text("timer.s"), 0, 59, 1);
	obs_properties_add_int(props, digitalMinutes, obs_module_text("timer.m"), 0, 59, 1);
	obs_properties_add_int(props, digitalSeconds, obs_module_text("timer.s"), 0, 59, 1);
	obs_properties_add_int(props, countdownSeconds, obs_module_text("timer.s"), 0, 999, 1);

	TimerRuntime runtime;
	if (auto *timer = static_cast<TimerSource *>(ptr)) {
		std::lock_guard lock(timer->mutex);
		runtime = timer->runtime;
	}
	auto *primary = obs_properties_add_button2(props, "primary", obs_module_text(primaryLabels[static_cast<int>(runtime.state)]), button, nullptr);
	auto *secondary = obs_properties_add_button2(props, "secondary", obs_module_text(runtime.mode == TimerMode::Stopwatch ? "timer.btn.reset" : "timer.btn.cancel"), button, nullptr);
	obs_property_set_enabled(primary, runtime.controllable() && (runtime.mode != TimerMode::Countdown || runtime.duration > 0));
	obs_property_set_enabled(secondary, runtime.state == TimerState::Paused || runtime.state == TimerState::Running);

	obs_properties_add_font(props, fontKey, obs_module_text("timer.font"));
	obs_properties_add_color(props, "font_color", obs_module_text("timer.text.color"));
	obs_properties_add_bool(props, "background_enabled", obs_module_text("timer.background.color.title"));
	obs_properties_add_color(props, "background_color", obs_module_text("timer.select.color"));
	for (size_t i = 0; i < std::size(paletteKeys); ++i) {
		auto *palette = list(paletteKeys[i], "timer.select.color");
		for (size_t j = 0; j < palettes[i].size(); ++j)
			obs_property_list_add_int(palette, palettes[i][j], static_cast<long long>(j));
	}
	obs_properties_add_int_slider(props, "opacity_bar", obs_module_text("timer.transparency"), 0, 100, 1);
	for (size_t i = 0; i < std::size(captions); ++i)
		obs_properties_add_text(props, captions[i], obs_module_text(i == 2 ? "timer.starting.text" : "timer.text"), OBS_TEXT_DEFAULT);
	obs_properties_add_text(props, "text_stop", obs_module_text("timer.ending.text"), OBS_TEXT_DEFAULT);
	return props;
}

} // namespace

MODULE_EXPORT const char *obs_module_description(void)
{
	return "PRISM Clock Widget source";
}

bool obs_module_load(void)
{
	obs_source_info info{};
	info.id = "prism_timer_source";
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_DO_NOT_DUPLICATE;
	info.icon_type = OBS_ICON_TYPE_TEXT;
	info.get_name = [](void *) { return obs_module_text("timer.source.name"); };
	info.create = create;
	info.destroy = destroy;
	info.get_defaults = defaults;
	info.get_properties = properties;
	info.update = update;
	info.video_tick = tick;
	info.video_render = render;
	info.get_width = [](void *data) { return static_cast<uint32_t>(dimensions(data).width()); };
	info.get_height = [](void *data) { return static_cast<uint32_t>(dimensions(data).height()); };
	obs_register_source(&info);
	obs_frontend_add_event_callback(frontendEvent, nullptr);
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(frontendEvent, nullptr);
}
