/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef ISTARTUPEXECUTOR_H
#define ISTARTUPEXECUTOR_H

#include "AsyncResult.h"
#include "IInterface.h"
#include "libprism-globals.h"

namespace pls {
struct IStartupExecutor;
using IStartupExecutorPtr = std::shared_ptr<IStartupExecutor>;
using IStartupExecutors = QList<IStartupExecutorPtr>;

struct IStartupExecutor : public IInterface {
	ENABLE_SHARED_FROM_THIS(IStartupExecutor)

	~IStartupExecutor() override = default;

	IID iid() const override { return IID::StartupExecutor; }

	virtual StartupExecutorIndex index() const = 0;
	virtual AsyncResult<void> execute() = 0;
};
}

#endif // ISTARTUPEXECUTOR_H
