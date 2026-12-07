// stick_zones.h - the controller sticks' dead zones (GitHub #195): the launcher keeps each one in whole percent of the
// stick's travel, 0 to 90 (CONTROLS' sliders); the game's settings file gets a part of the travel ("0.15", controls.cpp
// to_ini), which the runtime applies (gow3_pc/src/runtime_pad.cpp).
#pragma once

#include "json.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

// whole percent, 0 to 90, from text, a number or nothing (0)
inline int zone_percent(const json::Value *v) {
    double n = 0;
    if (v && v->kind == json::Value::String) n = std::atof(v->s.c_str());
    else if (v && v->kind == json::Value::Int) n = double(v->i);
    else if (v && v->kind == json::Value::Float) n = v->f;
    return std::clamp(int(std::lround(n)), 0, 90);
}
