#pragma once
#include <lvgl.h>
#include "data_types.h"

void ui_dashboard_build (lv_obj_t* parent);
void ui_dashboard_update(const SensorData& data);
void ui_dashboard_update_manual(const ManualStatusData& data);
void ui_dashboard_set_sample_rate(int sample_rate_sec);
