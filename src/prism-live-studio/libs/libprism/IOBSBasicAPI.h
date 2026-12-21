/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#ifndef IOBSBASICAPI_H
#define IOBSBASICAPI_H

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include <QString>

#include "IInterface.h"

struct obs_service;
typedef struct obs_service obs_service_t;

struct obs_output;
typedef struct obs_output obs_output_t;

struct obs_weak_output;
typedef struct obs_weak_output obs_weak_output_t;

struct obs_canvas;
typedef struct obs_canvas obs_canvas_t;

namespace pls {
struct IOBSBasicAPI;
using IOBSBasicAPIPtr = std::shared_ptr<IOBSBasicAPI>;
using IOBSBasicAPIs = QList<IOBSBasicAPIPtr>;

namespace details {
struct IOBSBasic;
using IOBSBasicPtr = std::shared_ptr<IOBSBasic>;

struct IOBSBasic {
	virtual ~IOBSBasic() = default;

	virtual bool isClosing() const = 0;
	virtual void resetOutputs() = 0;
	virtual void reloadCurrentSceneCollection() = 0;
	virtual QString getCurrentSceneCollectionPath() const = 0;
};
}

struct IOBSBasicAPI : public IInterface {
	virtual ~IOBSBasicAPI() = default;

	IID iid() const override { return IID::OBSBasicAPI; }

	virtual void resetOutputs() = 0;
	virtual void reloadCurrentSceneCollection() = 0;

	virtual void onExitApp() = 0;
	// only call once
	virtual void setOBSBasic(details::IOBSBasicPtr obsBasic) = 0;
	// UI thread only; returns OBS's resolved collection path without reconstructing directories.
	virtual QString getCurrentSceneCollectionPath() const = 0;
};
}

#endif // IOBSBASICAPI_H
