#pragma once
#include <lvgl.h>
#include "data_types.h"

void ui_map_build(lv_obj_t* parent);
void ui_map_update(const SensorData& data);
void ui_map_update_manual(const ManualStatusData& data);
