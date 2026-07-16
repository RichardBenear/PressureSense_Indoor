#pragma once
#include <lvgl.h>
#include "data_types.h"

// Must be called once after display_init()
void ui_manager_init();

// Called from ws_client status callback
void ui_manager_set_connected(bool connected);

// Data update entry points — called from message_handler callbacks
void ui_manager_on_sensor  (const SensorData&        data);
void ui_manager_on_config  (const ConfigData&        data);
void ui_manager_on_ack     (const AckData&           data);
void ui_manager_on_manual  (const ManualStatusData&  data);

// Expose tab panels for page additions that need to coordinate layout.
lv_obj_t* ui_manager_tab_dashboard();
lv_obj_t* ui_manager_tab_map();
