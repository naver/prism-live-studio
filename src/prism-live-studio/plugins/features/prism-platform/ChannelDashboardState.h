/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef CHANNELDASHBOARDSTATE_H
#define CHANNELDASHBOARDSTATE_H

namespace pls::dashboard {

enum class LiveState {
	Loading,
	Live,
	EndedByPlatform,
	StopByClick,
};

} // namespace pls::dashboard

#endif // CHANNELDASHBOARDSTATE_H
