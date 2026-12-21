/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once
#include "SceneTemplateModel.h"

#include <functional>

#include <QWidget>

enum class SceneTemplateInstallResult { Success, Failed, FailureHandled };
using SceneTemplateInstallFinishedCallback = std::function<void(SceneTemplateInstallResult)>;

// Install a downloaded scene template into OBS as a new scene collection.
// The callback reports the final install outcome:
// Success after the collection file is persisted and reload is requested;
// FailureHandled when a specific failure alert has already been shown;
// Failed for other failures that still need a generic alert.
void installSceneTemplate(const SceneTemplateItem &item, SceneTemplateInstallFinishedCallback onFinished);

// Returns the value of SupportExportTemplates from HKLM\SOFTWARE\OBS Studio.
bool isObsSupportExportTemplates();

// Show a file dialog to pick a local .overlay file and import it as a scene collection.
void importLocalOverlay(QWidget *parent);

// Show a save dialog and export the current OBS scene collection to a .overlay file.
void exportCurrentScenes(QWidget *parent);

// Register/unregister persistence for scene-template metadata in the active collection's
// modules object. OBS invokes the save callback with collection data on load and save.
void registerSceneTemplateCollectionDataCallback();
void unregisterSceneTemplateCollectionDataCallback();
void beginSceneTemplateCollectionChange();
void finishSceneTemplateCollectionChange();

// If the current scene collection was built from a scene template and any source is outdated,
// prompt the user to reinstall. Call this on every OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED.
void checkSceneTemplateSourceUpdate();
