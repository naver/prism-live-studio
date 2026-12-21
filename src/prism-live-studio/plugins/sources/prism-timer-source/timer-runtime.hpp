/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <algorithm>
#include <cstdint>

// The numeric mode and template values are part of saved scene collections.
enum class TimerMode { Current, Stream, Countdown, Stopwatch };
enum class TimerTemplate { Basic, Round, Flip, Message, Digital, Seconds };
enum class TimerState { Idle, Running, Paused, Finished };

struct TimerRuntime {
	TimerMode mode = TimerMode::Current;
	TimerTemplate style = TimerTemplate::Basic;
	int duration = 60;
	TimerState state = TimerState::Idle;
	std::int64_t accumulatedMs = 0;
	std::int64_t startedMs = 0;

	bool controllable() const { return mode == TimerMode::Countdown || mode == TimerMode::Stopwatch; }

	void reset()
	{
		state = TimerState::Idle;
		accumulatedMs = 0;
	}

	void configure(TimerMode newMode, TimerTemplate newStyle, int seconds)
	{
		if (mode != newMode || style != newStyle || duration != seconds) {
			mode = newMode;
			style = newStyle;
			duration = seconds;
			reset();
		}
	}

	std::int64_t elapsedMs(std::int64_t now) const { return accumulatedMs + (state == TimerState::Running ? std::max<std::int64_t>(0, now - startedMs) : 0); }

	bool finishIfDue(std::int64_t now)
	{
		if (mode != TimerMode::Countdown || state != TimerState::Running || elapsedMs(now) < duration * 1000LL)
			return false;
		state = TimerState::Finished;
		accumulatedMs = duration * 1000LL;
		return true;
	}

	void command(bool primary, std::int64_t now)
	{
		if (!controllable())
			return;
		finishIfDue(now);
		if (!primary) {
			if (state == TimerState::Running || state == TimerState::Paused)
				reset();
		} else if (state == TimerState::Finished) {
			reset();
		} else if (state == TimerState::Running) {
			accumulatedMs = elapsedMs(now);
			state = TimerState::Paused;
		} else if (mode == TimerMode::Stopwatch || duration > 0) {
			startedMs = now;
			state = TimerState::Running;
		}
	}

	std::int64_t seconds(std::int64_t now) const
	{
		if (mode == TimerMode::Countdown)
			return std::max<std::int64_t>(0, duration * 1000LL - elapsedMs(now) + 999) / 1000;
		return elapsedMs(now) / 1000;
	}
};
