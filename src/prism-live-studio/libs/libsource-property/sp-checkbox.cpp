/*
PRISM Live Studio
Copyright (c) 2020-present NAVER Corp.
GPL-2.0
*/

#include "sp-checkbox.hpp"

// No CSS is loaded here. SPCheckBox intentionally uses the OBS theme defaults.
SPCheckBox::SPCheckBox(QWidget *parent) : QCheckBox(parent) {}

SPCheckBox::SPCheckBox(const QString &text, QWidget *parent) : QCheckBox(text, parent) {}
