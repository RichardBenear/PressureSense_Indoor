#include "ui_manager.h"
#include "ui_dashboard.h"
#include "ui_map.h"
#include "ws_client.h"
#include "display_driver.h"

#include <WiFi.h>
#include <stdint.h>

enum UiTab : uint8_t {
    TAB_DASHBOARD = 0,
    TAB_MAP,
    TAB_COUNT
};

static lv_obj_t* _tabview      = nullptr;
static lv_obj_t* _tab_dash     = nullptr;
static lv_obj_t* _tab_map      = nullptr;
static lv_obj_t* _toast        = nullptr;
static lv_timer_t* _toast_timer = nullptr;
static lv_obj_t* _nav_btns[TAB_COUNT] = {nullptr};
static lv_obj_t* _nav_lbls[TAB_COUNT] = {nullptr};

// Tracks the two independent sources of "a zone is running" — a scheduled
// zone from sensorUpdate and a manual run — so the backlight timeout can be
// suppressed (and the display woken) whenever either is active.
static bool _sched_zone_active   = false;
static bool _manual_zone_active  = false;

static void update_zone_active() {
    display_set_zone_active(_sched_zone_active || _manual_zone_active);
}

static const lv_color_t COL_PAGE      = LV_COLOR_MAKE(0x0F, 0x14, 0x19);
static const lv_color_t COL_SHELL     = LV_COLOR_MAKE(0x15, 0x1F, 0x2A);
static const lv_color_t COL_PANEL     = LV_COLOR_MAKE(0x17, 0x20, 0x2B);
static const lv_color_t COL_BORDER    = LV_COLOR_MAKE(0x2A, 0x3F, 0x54);
static const lv_color_t COL_BLUE      = LV_COLOR_MAKE(0x0D, 0x6E, 0xFD);
static const lv_color_t COL_BLUE_DARK = LV_COLOR_MAKE(0x00, 0x52, 0xCC);
static const lv_color_t COL_TEXT      = LV_COLOR_MAKE(0xE8, 0xF4, 0xFD);
static const lv_color_t COL_DIM       = LV_COLOR_MAKE(0x8A, 0xB0, 0xCA);
static const lv_color_t COL_BLUE_SOFT = LV_COLOR_MAKE(0x60, 0xA5, 0xFA);

// ── Toast ─────────────────────────────────────────────────────────────────────
static void toast_expire_cb(lv_timer_t* t) {
    if (_toast) {
        lv_obj_del(_toast);
        _toast = nullptr;
    }
    lv_timer_del(t);
    _toast_timer = nullptr;
}

static void show_toast(const char* msg, bool success) {
    if (_toast) { lv_obj_del(_toast); _toast = nullptr; }
    if (_toast_timer) { lv_timer_del(_toast_timer); _toast_timer = nullptr; }

    _toast = lv_obj_create(lv_scr_act());
    lv_obj_set_size(_toast, 400, 60);
    lv_obj_align(_toast, LV_ALIGN_BOTTOM_MID, 0, -20);
    lv_obj_set_style_bg_color(_toast,
        success ? lv_color_hex(0x1E7E34) : lv_color_hex(0xBD2130), 0);
    lv_obj_set_style_radius(_toast, 8, 0);

    lv_obj_t* lbl = lv_label_create(_toast);
    lv_label_set_text(lbl, msg);
    lv_obj_set_style_text_color(lbl, lv_color_white(), 0);
    lv_obj_center(lbl);

    _toast_timer = lv_timer_create(toast_expire_cb, 3000, nullptr);
    lv_timer_set_repeat_count(_toast_timer, 1);
}

// ── Shared header navigation ─────────────────────────────────────────────────
static void base_obj(lv_obj_t* obj) {
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
}

static lv_obj_t* make_label(lv_obj_t* parent, const char* text, const lv_font_t* font, lv_color_t color) {
    lv_obj_t* label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    lv_obj_set_style_text_letter_space(label, 0, 0);
    return label;
}

static void style_nav_button(uint8_t idx, bool active) {
    if (!_nav_btns[idx] || !_nav_lbls[idx]) return;

    lv_obj_set_style_radius(_nav_btns[idx], 6, 0);
    lv_obj_set_style_border_width(_nav_btns[idx], active ? 1 : 0, 0);
    lv_obj_set_style_border_color(_nav_btns[idx], active ? COL_BLUE_DARK : COL_BORDER, 0);
    lv_obj_set_style_bg_opa(_nav_btns[idx], active ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_color(_nav_btns[idx], active ? COL_BLUE : COL_PANEL, 0);
    lv_obj_set_style_bg_grad_color(_nav_btns[idx], active ? COL_BLUE_DARK : COL_PANEL, 0);
    lv_obj_set_style_bg_grad_dir(_nav_btns[idx], LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_text_color(_nav_lbls[idx], active ? lv_color_white() : COL_DIM, 0);
}

static void update_nav(uint16_t active_idx) {
    for (uint8_t i = 0; i < TAB_COUNT; ++i) {
        style_nav_button(i, i == active_idx);
    }
}

static void nav_click_cb(lv_event_t* e) {
    uint16_t idx = (uint16_t)(uintptr_t)lv_event_get_user_data(e);
    if (!_tabview) return;

    lv_tabview_set_act(_tabview, idx, LV_ANIM_OFF);
    update_nav(idx);
}

static lv_obj_t* make_nav_button(lv_obj_t* parent,
                                 uint8_t idx,
                                 const char* text,
                                 lv_coord_t x,
                                 lv_coord_t w) {
    lv_obj_t* btn = lv_obj_create(parent);
    lv_obj_set_size(btn, w, 30);
    lv_obj_set_pos(btn, x, 12);
    base_obj(btn);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(btn, nav_click_cb, LV_EVENT_CLICKED, (void*)(uintptr_t)idx);

    lv_obj_t* lbl = make_label(btn, text, &lv_font_montserrat_12, COL_DIM);
    lv_obj_center(lbl);

    _nav_btns[idx] = btn;
    _nav_lbls[idx] = lbl;
    return btn;
}

static void build_header(lv_obj_t* parent) {
    lv_obj_t* header = lv_obj_create(parent);
    lv_obj_set_size(header, 800, 54);
    lv_obj_set_pos(header, 0, 0);
    base_obj(header);
    lv_obj_set_style_bg_color(header, COL_PANEL, 0);
    lv_obj_set_style_bg_grad_color(header, COL_SHELL, 0);
    lv_obj_set_style_bg_grad_dir(header, LV_GRAD_DIR_HOR, 0);
    lv_obj_set_style_border_width(header, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(header, COL_BORDER, 0);
    lv_obj_set_style_border_side(header, LV_BORDER_SIDE_BOTTOM, 0);

    lv_obj_t* logo_ring = lv_obj_create(header);
    lv_obj_set_size(logo_ring, 38, 38);
    lv_obj_set_pos(logo_ring, 16, 8);
    base_obj(logo_ring);
    lv_obj_set_style_radius(logo_ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(logo_ring, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(logo_ring, 2, 0);
    lv_obj_set_style_border_color(logo_ring, COL_BORDER, 0);

    lv_obj_t* logo = lv_arc_create(header);
    lv_obj_set_size(logo, 30, 30);
    lv_obj_set_pos(logo, 20, 12);
    lv_arc_set_bg_angles(logo, 205, 335);
    lv_arc_set_angles(logo, 205, 292);
    lv_obj_set_style_arc_width(logo, 4, LV_PART_MAIN);
    lv_obj_set_style_arc_width(logo, 4, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(logo, COL_SHELL, LV_PART_MAIN);
    lv_obj_set_style_arc_color(logo, COL_BLUE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(logo, LV_OPA_TRANSP, 0);
    lv_obj_remove_style(logo, nullptr, LV_PART_KNOB);
    lv_obj_clear_flag(logo, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t* pointer = make_label(header, "^", &lv_font_montserrat_16, LV_COLOR_MAKE(0xEF, 0x44, 0x44));
    lv_obj_set_pos(pointer, 34, 13);

    lv_obj_t* pivot = lv_obj_create(header);
    lv_obj_set_size(pivot, 5, 5);
    lv_obj_set_pos(pivot, 32, 26);
    base_obj(pivot);
    lv_obj_set_style_radius(pivot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(pivot, LV_COLOR_MAKE(0xEF, 0x44, 0x44), 0);

    lv_obj_t* brand_pressure = make_label(header, "PRESSURE", &lv_font_montserrat_20, COL_TEXT);
    lv_obj_set_pos(brand_pressure, 66, 17);
    lv_obj_t* brand_sense = make_label(header, "SENSE", &lv_font_montserrat_20, COL_BLUE);
    lv_obj_set_pos(brand_sense, 181, 17);

    lv_obj_t* title = make_label(header, "\xE2\x80\xA2 INDOOR MONITOR \xE2\x80\xA2", &lv_font_montserrat_16, COL_BLUE_SOFT);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -9);

    // Reachability hint for the OTA endpoint (http://<host-or-ip>/update) —
    // IP is fixed for the boot session, so it's set once here rather than
    // wired up to a WiFi-reconnect callback.
    char net_info[64];
    snprintf(net_info, sizeof(net_info), "indoor-display.local \xE2\x80\xA2 %s",
              WiFi.localIP().toString().c_str());
    lv_obj_t* net_label = make_label(header, net_info, &lv_font_montserrat_12, COL_DIM);
    lv_obj_align(net_label, LV_ALIGN_CENTER, 0, 11);

    make_nav_button(header, TAB_DASHBOARD, LV_SYMBOL_HOME " CHART", 560, 92);
    make_nav_button(header, TAB_MAP, LV_SYMBOL_IMAGE " MAP", 676, 92);
    update_nav(TAB_DASHBOARD);
}

// ── Tab switch callback — kept small so adding a MAP tab later was straightforward.
static void tab_changed_cb(lv_event_t* e) {
    uint16_t idx = lv_tabview_get_tab_act((lv_obj_t*)lv_event_get_target(e));
    update_nav(idx);
}

// ── Public ────────────────────────────────────────────────────────────────────
void ui_manager_init() {
    lv_obj_t* scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, COL_PAGE, 0);

    build_header(scr);

    // The visible navigation lives in the shared header above.
    _tabview = lv_tabview_create(scr, LV_DIR_TOP, 0);
    lv_obj_set_size(_tabview, 800, 426);
    lv_obj_set_pos(_tabview, 0, 54);
    lv_obj_set_style_bg_color(_tabview, COL_PAGE, 0);
    lv_obj_add_flag(lv_tabview_get_tab_btns(_tabview), LV_OBJ_FLAG_HIDDEN);

    _tab_dash = lv_tabview_add_tab(_tabview, LV_SYMBOL_HOME  " Dashboard");
    _tab_map  = lv_tabview_add_tab(_tabview, LV_SYMBOL_IMAGE " Map");

    lv_obj_add_event_cb(_tabview, tab_changed_cb, LV_EVENT_VALUE_CHANGED, nullptr);

    ui_dashboard_build(_tab_dash);
    ui_map_build(_tab_map);
}

lv_obj_t* ui_manager_tab_dashboard() { return _tab_dash;   }
lv_obj_t* ui_manager_tab_map()       { return _tab_map;    }

void ui_manager_set_connected(bool connected) {
    if (connected) {
        ws_send("{\"cmd\":\"getConfig\"}");
    }
}

void ui_manager_on_sensor(const SensorData& data) {
    ui_dashboard_set_sample_rate(data.sampleRateSec);
    ui_dashboard_update(data);
    ui_map_update(data);

    // Deliberately zoneNumber, not allOff: allOff is a pressure-recovery
    // heuristic on the Master (currentPressure >= 59 PSI) that can lag well
    // after a scheduled zone's time window actually closes (zoneNumber goes
    // back to "0" immediately, independent of pressure) -- using allOff here
    // held the backlight on long after zones actually stopped.
    _sched_zone_active = data.zoneNumber.length() && data.zoneNumber != "0";
    update_zone_active();
}

void ui_manager_on_config(const ConfigData& data) {
    ui_dashboard_set_sample_rate(data.sampleRateSec);
}

void ui_manager_on_ack(const AckData& data) {
    char buf[128];
    snprintf(buf, sizeof(buf), "%s: %s", data.cmd.c_str(), data.message.c_str());
    show_toast(buf, data.success);
}

void ui_manager_on_manual(const ManualStatusData& data) {
    ui_dashboard_update_manual(data);
    ui_map_update_manual(data);

    _manual_zone_active = !data.runs.empty();
    update_zone_active();
}
