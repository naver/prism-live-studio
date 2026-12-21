/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#pragma once
#include <obs.h>
#include <QPointer>

class OBSBasic;
class OBSBasicProperties;

// if return true here, upper function need to return soon
bool TryOpenPrismProperties(OBSBasic *, obs_source_t *source, QPointer<OBSBasicProperties> *properties_pp);

bool TryControlPrismInteraction(obs_source_t *source, bool open);

void OnPrismSceneItemRemoved(void *data, calldata_t *params);