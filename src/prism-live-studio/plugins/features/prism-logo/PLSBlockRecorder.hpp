/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once

#include <chrono>
#include <string>
#include <vector>
#include <utility>
#include <cassert>
#include <QString>

#include <liblog.h>

static const auto HEARTBEAT_INTERVAL = 500; // in milliseconds
static const auto SRE_BLOCK_TIMEOUT = 2000; // in milliseconds

class PLSBlockRecorder {
public:

	void Reset()
	{
		if (current_blocked) {
			current_blocked = false;
			PLS_INFO("MainFrame", "[PLSBlockDump] temp block reset");
		}
	}

	void UpdateBlockState(bool ui_blocked, std::string blockPos = std::string())
	{
		if (current_blocked == ui_blocked)
			return;

		auto now_time = GetCurrentTimeMs();
		if (ui_blocked) {
			++block_count;
			current_blocked = true;
			blocked_pos = blockPos;
			block_start_time_ms = now_time - SRE_BLOCK_TIMEOUT;
			PLS_LOGEX(PLS_LOG_INFO, "MainFrame", {{"Position", blockPos.c_str()}}, "[PLSBlockDump] temp block occurred %lld times, position=%s", (long long)block_count, blockPos.c_str());
		} else {
			current_blocked = false;
			auto block_time = now_time - block_start_time_ms;
			auto tm = std::to_string(block_time) + std::string(" ms");
			PLS_LOGEX(PLS_LOG_INFO, "MainFrame", {{"Position", blocked_pos.c_str()}, {"Duration", tm.c_str()}}, "[PLSBlockDump] temp block restored after %lld ms", (long long)block_time);
		}
	}

protected:
	int64_t GetCurrentTimeMs()
	{
		auto now = std::chrono::steady_clock::now();
		auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
		return ms;
	}

private:
	bool current_blocked = false;
	std::string blocked_pos;
	int64_t block_start_time_ms = 0;
	int64_t block_count = 0;
};
