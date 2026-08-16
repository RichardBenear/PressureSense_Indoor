#include "ui_dashboard.h"

#include <math.h>
#include <string.h>

LV_IMG_DECLARE(water_waves_bg);

// ── Widget handles ────────────────────────────────────────────────────────────
static lv_obj_t* _status_dot       = nullptr;
static lv_obj_t* _status_system    = nullptr;
static lv_obj_t* _status_location  = nullptr;
static lv_obj_t* _status_sample    = nullptr;

static lv_obj_t* _gauge_arc        = nullptr;
static lv_obj_t* _psi_label        = nullptr;
static lv_obj_t* _psi_unit         = nullptr;

static lv_obj_t* _avg_value        = nullptr;
static lv_obj_t* _status_value     = nullptr;
static lv_obj_t* _runtime_value    = nullptr;
static lv_obj_t* _runtime_wx_value = nullptr;
static lv_obj_t* _ctrl_value       = nullptr;

static lv_obj_t* _zone_card        = nullptr;
static lv_obj_t* _zone_name_lbl    = nullptr;
static lv_obj_t* _zone_ctrl_lbl    = nullptr;
static lv_obj_t* _zone_start_lbl   = nullptr;
static lv_obj_t* _zone_run_lbl     = nullptr;
static lv_obj_t* _zone_days_lbl    = nullptr;
static lv_obj_t* _idle_panel       = nullptr;

static bool       _manual_active   = false;
static String     _manual_key;
static SensorData _last_sensor;

static lv_obj_t* _chart_card       = nullptr;
static lv_obj_t* _chart            = nullptr;
static lv_chart_series_t* _chart_series = nullptr;
static lv_chart_series_t* _chart_alert_series = nullptr;
static lv_obj_t* _axis_oldest      = nullptr;
static lv_obj_t* _axis_middle      = nullptr;
static lv_obj_t* _axis_now         = nullptr;
static lv_obj_t* _legend_pressure  = nullptr;
static lv_obj_t* _footer_wifi      = nullptr;
static lv_obj_t* _footer_uptime    = nullptr;

// ── Palette, matching the web dashboard as closely as LVGL allows ────────────
static lv_color_t col_page;
static lv_color_t col_shell;
static lv_color_t col_panel;
static lv_color_t col_panel_2;
static lv_color_t col_border;
static lv_color_t col_blue;
static lv_color_t col_blue_soft;
static lv_color_t col_text;
static lv_color_t col_dim;
static lv_color_t col_head;
static lv_color_t col_green;
static lv_color_t col_warn;
static lv_color_t col_red;

static uint32_t first_update_ms = 0;
static int chart_sample_rate_sec = 30;

static const lv_font_t* FONT_TINY = &lv_font_montserrat_12;
static constexpr uint16_t CHART_SAMPLE_COUNT = 480;
static constexpr float CHART_MAX_PSI = 70.0f;
static constexpr lv_coord_t CHART_X = 34;
static constexpr lv_coord_t CHART_Y = 42;
static constexpr lv_coord_t CHART_W = 513;
static constexpr lv_coord_t CHART_H = 258;
static constexpr uint8_t CHART_RIGHT_PAD_SAMPLES = 12;
static constexpr uint16_t CHART_POINT_COUNT = CHART_SAMPLE_COUNT + CHART_RIGHT_PAD_SAMPLES;
static constexpr uint8_t ZONE_MARKER_COUNT = 8;

static lv_coord_t chart_pressure_points[CHART_POINT_COUNT];
static lv_coord_t chart_alert_points[CHART_POINT_COUNT];
static bool chart_has_sample = false;
static int16_t zone_marker_age[ZONE_MARKER_COUNT];

// ── Helpers ──────────────────────────────────────────────────────────────────
// Palette mirrors the web UI's contrast & typography update: brighter
// secondary text/labels, amber panel-title accent, brighter status colors.
static void init_palette() {
    col_page      = lv_color_hex(0x0F1419);
    col_shell     = lv_color_hex(0x151F2A);
    col_panel     = lv_color_hex(0x17202B);
    col_panel_2   = lv_color_hex(0x1A232F);
    col_border    = lv_color_hex(0x33495F);
    col_blue      = lv_color_hex(0x0D6EFD);
    col_blue_soft = lv_color_hex(0x7EC1FF);
    col_text      = lv_color_hex(0xF2F7FC);
    col_dim       = lv_color_hex(0xD6E6F4);
    col_head      = lv_color_hex(0xF4B740);
    col_green     = lv_color_hex(0x34D873);
    col_warn      = lv_color_hex(0xFBBF24);
    col_red       = lv_color_hex(0xF87171);
}

static void base_obj(lv_obj_t* obj) {
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
}

static void style_panel(lv_obj_t* obj, uint8_t radius = 8) {
    base_obj(obj);
    lv_obj_set_style_bg_color(obj, col_panel, 0);
    lv_obj_set_style_bg_grad_color(obj, col_shell, 0);
    lv_obj_set_style_bg_grad_dir(obj, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_90, 0);
    lv_obj_set_style_border_width(obj, 1, 0);
    lv_obj_set_style_border_color(obj, col_border, 0);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_style_shadow_width(obj, 6, 0);
    lv_obj_set_style_shadow_opa(obj, LV_OPA_20, 0);
    lv_obj_set_style_shadow_color(obj, lv_color_black(), 0);
}

static lv_obj_t* make_label(lv_obj_t* parent, const char* text, const lv_font_t* font, lv_color_t color) {
    lv_obj_t* label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    lv_obj_set_style_text_letter_space(label, 0, 0);
    return label;
}

static lv_obj_t* make_card_label(lv_obj_t* parent, const char* text, lv_color_t color = col_dim) {
    lv_obj_t* label = make_label(parent, text, FONT_TINY, color);
    lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
    return label;
}

static lv_obj_t* make_stat(lv_obj_t* parent, const char* label, lv_coord_t x, lv_coord_t y, lv_coord_t w, lv_coord_t h) {
    lv_obj_t* card = lv_obj_create(parent);
    lv_obj_set_size(card, w, h);
    lv_obj_set_pos(card, x, y);
    style_panel(card, 7);
    lv_obj_set_style_pad_all(card, 8, 0);

    lv_obj_t* lab = make_card_label(card, label);
    lv_obj_set_pos(lab, 0, 0);

    lv_obj_t* value = make_label(card, "-", &lv_font_montserrat_16, col_blue_soft);
    lv_obj_set_pos(value, 0, 20);
    return value;
}

// Master already pre-formats this as space-separated 2-letter abbreviations
// ("Su Mo Tu We Th Fr Sa"), or "NONE" when no zone is active -- see
// formatDaysForDisplay() in PressureSense_Master/src/main.cpp. Nothing to
// expand here, just normalize the empty/off cases.
static String expand_days(const String& days) {
    if (!days.length() || days == "NONE") return "-";
    return days;
}

static const char* psi_status_text(float psi) {
    switch (psiLevel(psi)) {
        case PsiLevel::PSI_LOW:     return "LOW";
        case PsiLevel::PSI_CAUTION: return "CAUTION";
        default:                    return "OK";
    }
}

static lv_color_t psi_status_color(float psi) {
    switch (psiLevel(psi)) {
        case PsiLevel::PSI_LOW:     return col_red;
        case PsiLevel::PSI_CAUTION: return col_warn;
        default:                    return col_green;
    }
}

// Matches buildPressureStatus()/updateStatStatus() on the master — status is
// computed there against the active zone's target PSI, not just absolute psi.
static lv_color_t master_status_color(const String& status) {
    if (status == "OK")   return col_green;
    if (status == "WARN") return col_warn;
    if (status == "HIGH" || status == "LOW") return col_red;
    return col_dim;
}

static void set_text(lv_obj_t* obj, const char* text) {
    if (obj) {
        const char* next = text && text[0] ? text : "-";
        const char* current = lv_label_get_text(obj);
        if (!current || strcmp(current, next) != 0) {
            lv_label_set_text(obj, next);
        }
    }
}

static void set_hidden(lv_obj_t* obj, bool hidden) {
    if (!obj) return;

    bool is_hidden = lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN);
    if (hidden && !is_hidden) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    } else if (!hidden && is_hidden) {
        lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

static void format_one_decimal(char* out, size_t out_len, float value) {
    int scaled = (int)lroundf(value * 10.0f);
    int whole = scaled / 10;
    int frac = abs(scaled % 10);
    snprintf(out, out_len, "%d.%d", whole, frac);
}

static bool parse_hhmm(const String& time, int* minutes_out) {
    if (!minutes_out || time.length() < 4) return false;

    int sep = time.indexOf(':');
    if (sep <= 0 || sep + 2 >= (int)time.length()) return false;

    int hour = time.substring(0, sep).toInt();
    int minute = time.substring(sep + 1, sep + 3).toInt();
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59) return false;

    *minutes_out = hour * 60 + minute;
    return true;
}

static void format_time_offset(char* out, size_t out_len, int base_minutes, int sample_offset) {
    int delta_seconds = sample_offset * chart_sample_rate_sec;
    int total_minutes = base_minutes + (delta_seconds / 60);
    total_minutes %= 24 * 60;
    if (total_minutes < 0) total_minutes += 24 * 60;

    snprintf(out, out_len, "%02d:%02d", total_minutes / 60, total_minutes % 60);
}

static void update_chart_axis_times(const String& time) {
    int now_minutes = 0;
    if (!parse_hhmm(time, &now_minutes)) return;

    char oldest[8];
    char middle[8];
    char now[8];
    format_time_offset(oldest, sizeof(oldest), now_minutes, -CHART_SAMPLE_COUNT);
    format_time_offset(middle, sizeof(middle), now_minutes, -(CHART_SAMPLE_COUNT / 2));
    format_time_offset(now, sizeof(now), now_minutes, 0);

    set_text(_axis_oldest, oldest);
    set_text(_axis_middle, middle);
    set_text(_axis_now, now);
}

static void expire_zone_change_markers() {
    for (uint8_t i = 0; i < ZONE_MARKER_COUNT; ++i) {
        if (zone_marker_age[i] < 0) continue;

        if (zone_marker_age[i] >= (int16_t)CHART_SAMPLE_COUNT) {
            zone_marker_age[i] = -1;
        }
    }
}

static void update_zone_change_markers() {
    expire_zone_change_markers();
    if (_chart) lv_obj_invalidate(_chart);
}

static void age_zone_change_markers() {
    for (uint8_t i = 0; i < ZONE_MARKER_COUNT; ++i) {
        if (zone_marker_age[i] >= 0) {
            ++zone_marker_age[i];
        }
    }
    // No invalidate here: add_chart_sample() already invalidated the chart
    // this tick, so a second invalidate would only add redraw cost.
    expire_zone_change_markers();
}

static void add_zone_change_marker() {
    uint8_t slot = 0;
    int16_t oldest_age = -1;

    for (uint8_t i = 0; i < ZONE_MARKER_COUNT; ++i) {
        if (zone_marker_age[i] < 0) {
            slot = i;
            oldest_age = CHART_SAMPLE_COUNT;
            break;
        }
        if (zone_marker_age[i] > oldest_age) {
            oldest_age = zone_marker_age[i];
            slot = i;
        }
    }

    zone_marker_age[slot] = 0;
    update_zone_change_markers();
}

static void reset_zone_change_markers() {
    for (uint8_t i = 0; i < ZONE_MARKER_COUNT; ++i) {
        zone_marker_age[i] = -1;
    }
}

static void chart_draw_cb(lv_event_t* e) {
    if (lv_event_get_code(e) != LV_EVENT_DRAW_POST_END || !_chart_series) return;

    lv_obj_t* chart = lv_event_get_target(e);
    lv_draw_ctx_t* draw_ctx = lv_event_get_draw_ctx(e);
    if (!chart || !draw_ctx) return;

    lv_area_t chart_area;
    lv_obj_get_coords(chart, &chart_area);

    lv_draw_line_dsc_t marker_dsc;
    lv_draw_line_dsc_init(&marker_dsc);
    marker_dsc.color = col_warn;
    marker_dsc.width = 2;
    marker_dsc.opa = LV_OPA_70;
    marker_dsc.dash_width = 5;
    marker_dsc.dash_gap = 5;

    for (uint8_t i = 0; i < ZONE_MARKER_COUNT; ++i) {
        if (zone_marker_age[i] < 0 || zone_marker_age[i] >= (int16_t)CHART_SAMPLE_COUNT) continue;

        uint16_t point_id = CHART_SAMPLE_COUNT - 1 - zone_marker_age[i];
        lv_point_t point;
        lv_chart_get_point_pos_by_id(chart, _chart_series, point_id, &point);

        lv_point_t p1;
        p1.x = chart_area.x1 + point.x;
        p1.y = chart_area.y1 + 1;
        lv_point_t p2;
        p2.x = p1.x;
        p2.y = chart_area.y2 - 1;
        lv_draw_line(draw_ctx, &marker_dsc, &p1, &p2);
    }
}

static void reset_chart_points() {
    for (uint16_t i = 0; i < CHART_POINT_COUNT; ++i) {
        chart_pressure_points[i] = LV_CHART_POINT_NONE;
        chart_alert_points[i] = LV_CHART_POINT_NONE;
    }
    chart_has_sample = false;
}

static void add_chart_sample(lv_coord_t pressure, bool alert) {
    if (!chart_has_sample) {
        chart_pressure_points[CHART_SAMPLE_COUNT - 2] = pressure;
        chart_pressure_points[CHART_SAMPLE_COUNT - 1] = pressure;
        chart_alert_points[CHART_SAMPLE_COUNT - 2] = alert ? pressure : LV_CHART_POINT_NONE;
        chart_alert_points[CHART_SAMPLE_COUNT - 1] = alert ? pressure : LV_CHART_POINT_NONE;
        chart_has_sample = true;
        lv_chart_refresh(_chart);
        return;
    }

    memmove(chart_pressure_points, chart_pressure_points + 1,
            (CHART_SAMPLE_COUNT - 1) * sizeof(chart_pressure_points[0]));
    memmove(chart_alert_points, chart_alert_points + 1,
            (CHART_SAMPLE_COUNT - 1) * sizeof(chart_alert_points[0]));

    chart_pressure_points[CHART_SAMPLE_COUNT - 1] = pressure;
    chart_alert_points[CHART_SAMPLE_COUNT - 1] = alert ? pressure : LV_CHART_POINT_NONE;

    for (uint16_t i = CHART_SAMPLE_COUNT; i < CHART_POINT_COUNT; ++i) {
        chart_pressure_points[i] = LV_CHART_POINT_NONE;
        chart_alert_points[i] = LV_CHART_POINT_NONE;
    }

    lv_chart_refresh(_chart);
}

// ── Build ────────────────────────────────────────────────────────────────────
void ui_dashboard_build(lv_obj_t* parent) {
    init_palette();

    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(parent, col_page, 0);
    lv_obj_set_style_pad_all(parent, 0, 0);

    lv_obj_t* bg = lv_img_create(parent);
    lv_img_set_src(bg, &water_waves_bg);
    lv_obj_set_pos(bg, 0, 0);
    lv_obj_clear_flag(bg, LV_OBJ_FLAG_CLICKABLE);

    // Body.
    lv_obj_t* body = lv_obj_create(parent);
    lv_obj_set_size(body, 800, 394);
    lv_obj_set_pos(body, 0, 0);
    base_obj(body);
    lv_obj_set_style_bg_color(body, col_page, 0);
    lv_obj_set_style_bg_opa(body, LV_OPA_TRANSP, 0);

    lv_obj_t* left = lv_obj_create(body);
    lv_obj_set_size(left, 210, 364);
    lv_obj_set_pos(left, 5, 14);
    base_obj(left);
    lv_obj_set_style_bg_opa(left, LV_OPA_TRANSP, 0);

    lv_obj_t* gauge_card = lv_obj_create(left);
    lv_obj_set_size(gauge_card, 210, 126);
    lv_obj_set_pos(gauge_card, 0, 0);
    style_panel(gauge_card, 9);
    lv_obj_set_style_pad_all(gauge_card, 10, 0);
    make_card_label(gauge_card, "LIVE PRESSURE", col_head);
    lv_obj_set_pos(lv_obj_get_child(gauge_card, -1), 43, 0);

    _gauge_arc = lv_arc_create(gauge_card);
    lv_obj_set_size(_gauge_arc, 126, 82);
    lv_obj_set_pos(_gauge_arc, 56, 18);
    lv_arc_set_range(_gauge_arc, 0, 100);
    lv_arc_set_bg_angles(_gauge_arc, 200, 340);
    lv_arc_set_angles(_gauge_arc, 200, 200);
    lv_obj_set_style_arc_width(_gauge_arc, 8, LV_PART_MAIN);
    lv_obj_set_style_arc_width(_gauge_arc, 8, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(_gauge_arc, lv_color_hex(0x1E2D3D), LV_PART_MAIN);
    lv_obj_set_style_arc_color(_gauge_arc, col_blue, LV_PART_INDICATOR);
    lv_obj_remove_style(_gauge_arc, nullptr, LV_PART_KNOB);
    lv_obj_clear_flag(_gauge_arc, LV_OBJ_FLAG_CLICKABLE);

    _psi_label = make_label(gauge_card, "-", &lv_font_montserrat_28, col_text);
    lv_obj_align(_psi_label, LV_ALIGN_CENTER, 0, 16);
    _psi_unit = make_label(gauge_card, "PSI", FONT_TINY, col_dim);
    lv_obj_align(_psi_unit, LV_ALIGN_BOTTOM_MID, 0, -2);

    _avg_value     = make_stat(left, "AVG PSI", 0,   133, 99, 56);
    _status_value  = make_stat(left, "STATUS", 111, 133, 99, 56);
    // RUNTIME/REMAINING are 72 tall (was 56, +16) to fit the 2-line Wx Adj/
    // Deficit sub-line without clipping -- the extra 16px is reclaimed from
    // _zone_card below (105->89), which had slack in its own line spacing.
    _runtime_value = make_stat(left, "RUNTIME", 0,   196, 99, 72);
    _ctrl_value    = make_stat(left, "REMAINING", 111, 196, 99, 72);

    // Wx Adj / Deficit sub-line -- RUNTIME card only. FONT_TINY (12px) is the
    // smallest font compiled into this build (lv_conf.h enables 12/14/16/20/
    // 24/28/48 only); the web pages' equivalent text uses 10px, not
    // available here.
    _runtime_wx_value = make_label(lv_obj_get_parent(_runtime_value), "", FONT_TINY, col_dim);
    lv_label_set_long_mode(_runtime_wx_value, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(_runtime_wx_value, 83); // card inner width: 99 - 2*8 padding
    lv_obj_set_pos(_runtime_wx_value, 0, 40);

    // Shrunk from 105 to 89 (-16, given back to the RUNTIME/REMAINING row
    // above) and pad_all tightened 10->7; internal line spacing tightened
    // 16px->14px per row to still fit all 5 lines (title + 4 fields)
    // comfortably within the shorter card.
    _zone_card = lv_obj_create(left);
    lv_obj_set_size(_zone_card, 210, 89);
    lv_obj_set_pos(_zone_card, 0, 275);
    style_panel(_zone_card, 8);
    lv_obj_set_style_pad_all(_zone_card, 7, 0);
    lv_obj_set_style_border_side(_zone_card, LV_BORDER_SIDE_FULL, 0);
    make_card_label(_zone_card, "ACTIVE ZONE");
    lv_obj_set_pos(lv_obj_get_child(_zone_card, -1), 0, 0);
    _zone_name_lbl = make_label(_zone_card, "-", FONT_TINY, col_text);
    lv_label_set_long_mode(_zone_name_lbl, LV_LABEL_LONG_DOT);
    lv_obj_set_width(_zone_name_lbl, 190);
    lv_obj_set_pos(_zone_name_lbl, 0, 14);
    _zone_ctrl_lbl = make_label(_zone_card, "-", FONT_TINY, col_dim);
    lv_label_set_long_mode(_zone_ctrl_lbl, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(_zone_ctrl_lbl, 190);
    lv_obj_set_pos(_zone_ctrl_lbl, 0, 28);
    _zone_start_lbl = make_label(_zone_card, "-", FONT_TINY, col_dim);
    lv_label_set_long_mode(_zone_start_lbl, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(_zone_start_lbl, 106);
    lv_obj_set_pos(_zone_start_lbl, 0, 42);
    _zone_run_lbl = make_label(_zone_card, "-", FONT_TINY, col_dim);
    lv_label_set_long_mode(_zone_run_lbl, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(_zone_run_lbl, 78);
    lv_obj_set_pos(_zone_run_lbl, 112, 42);
    _zone_days_lbl = make_label(_zone_card, "-", FONT_TINY, col_dim);
    lv_label_set_long_mode(_zone_days_lbl, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(_zone_days_lbl, 190);
    lv_obj_set_pos(_zone_days_lbl, 0, 56);

    _idle_panel = lv_obj_create(left);
    lv_obj_set_size(_idle_panel, 210, 89);
    lv_obj_set_pos(_idle_panel, 0, 275);
    style_panel(_idle_panel, 8);
    lv_obj_t* idle_lbl = make_label(_idle_panel, LV_SYMBOL_PAUSE " SYSTEM IDLE", &lv_font_montserrat_16, col_dim);
    lv_obj_center(idle_lbl);
    lv_obj_add_flag(_idle_panel, LV_OBJ_FLAG_HIDDEN);

    // Right side chart card.
    _chart_card = lv_obj_create(body);
    lv_obj_set_size(_chart_card, 556, 364);
    lv_obj_set_pos(_chart_card, 228, 14);
    style_panel(_chart_card, 9);
    lv_obj_set_style_pad_all(_chart_card, 14, 0);

    lv_obj_t* chart_title = make_label(_chart_card, "PRESSURE HISTORY", &lv_font_montserrat_16, col_head);
    lv_obj_set_pos(chart_title, 0, 0);

    make_label(_chart_card, "70", FONT_TINY, col_dim);
    lv_obj_set_pos(lv_obj_get_child(_chart_card, -1), 4, 34);
    make_label(_chart_card, "60", FONT_TINY, col_dim);
    lv_obj_set_pos(lv_obj_get_child(_chart_card, -1), 4, 71);
    make_label(_chart_card, "50", FONT_TINY, col_dim);
    lv_obj_set_pos(lv_obj_get_child(_chart_card, -1), 4, 108);
    make_label(_chart_card, "40", FONT_TINY, col_dim);
    lv_obj_set_pos(lv_obj_get_child(_chart_card, -1), 4, 145);
    make_label(_chart_card, "30", FONT_TINY, col_dim);
    lv_obj_set_pos(lv_obj_get_child(_chart_card, -1), 4, 182);
    make_label(_chart_card, "20", FONT_TINY, col_dim);
    lv_obj_set_pos(lv_obj_get_child(_chart_card, -1), 4, 219);
    make_label(_chart_card, "10", FONT_TINY, col_dim);
    lv_obj_set_pos(lv_obj_get_child(_chart_card, -1), 4, 256);
    make_label(_chart_card, "0", FONT_TINY, col_dim);
    lv_obj_set_pos(lv_obj_get_child(_chart_card, -1), 12, 292);

    _chart = lv_chart_create(_chart_card);
    lv_obj_set_size(_chart, CHART_W, CHART_H);
    lv_obj_set_pos(_chart, CHART_X, CHART_Y);
    lv_chart_set_type(_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_range(_chart, LV_CHART_AXIS_PRIMARY_Y, 0, (lv_coord_t)CHART_MAX_PSI);
    lv_chart_set_point_count(_chart, CHART_POINT_COUNT);
    lv_chart_set_div_line_count(_chart, 8, 8);
    lv_obj_set_style_bg_color(_chart, col_page, 0);
    lv_obj_set_style_bg_opa(_chart, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(_chart, col_border, 0);
    lv_obj_set_style_border_width(_chart, 1, 0);
    lv_obj_set_style_radius(_chart, 6, 0);
    lv_obj_set_style_line_color(_chart, lv_color_hex(0x24384A), LV_PART_MAIN);
    lv_obj_set_style_line_width(_chart, 1, LV_PART_MAIN);
    lv_obj_set_style_line_width(_chart, 2, LV_PART_ITEMS);
    reset_chart_points();
    reset_zone_change_markers();
    _chart_series = lv_chart_add_series(_chart, col_blue, LV_CHART_AXIS_PRIMARY_Y);
    _chart_alert_series = lv_chart_add_series(_chart, col_red, LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_ext_y_array(_chart, _chart_series, chart_pressure_points);
    lv_chart_set_ext_y_array(_chart, _chart_alert_series, chart_alert_points);
    lv_obj_add_event_cb(_chart, chart_draw_cb, LV_EVENT_DRAW_POST_END, nullptr);

    _axis_oldest = make_label(_chart_card, "-480", FONT_TINY, col_dim);
    lv_obj_set_pos(_axis_oldest, 34, 300);
    _axis_middle = make_label(_chart_card, "-240", FONT_TINY, col_dim);
    lv_obj_set_pos(_axis_middle, 261, 300);
    _axis_now = make_label(_chart_card, "NOW", FONT_TINY, col_dim);
    lv_obj_set_pos(_axis_now, 505, 300);

    lv_obj_t* legend_line = lv_obj_create(_chart_card);
    lv_obj_set_size(legend_line, 22, 3);
    lv_obj_set_pos(legend_line, 34, 328);
    base_obj(legend_line);
    lv_obj_set_style_bg_color(legend_line, col_blue, 0);
    _legend_pressure = make_label(_chart_card, "PRESSURE", FONT_TINY, col_dim);
    lv_obj_set_pos(_legend_pressure, 64, 322);
    lv_obj_t* out_dot = lv_obj_create(_chart_card);
    lv_obj_set_size(out_dot, 8, 8);
    lv_obj_set_pos(out_dot, 164, 325);
    base_obj(out_dot);
    lv_obj_set_style_radius(out_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(out_dot, col_red, 0);
    make_label(_chart_card, "OUT OF RANGE", FONT_TINY, col_dim);
    lv_obj_set_pos(lv_obj_get_child(_chart_card, -1), 180, 322);

    // Footer strip.
    lv_obj_t* footer = lv_obj_create(parent);
    lv_obj_set_size(footer, 800, 32);
    lv_obj_set_pos(footer, 0, 394);
    base_obj(footer);
    lv_obj_set_style_bg_color(footer, col_shell, 0);
    lv_obj_set_style_border_width(footer, 1, 0);
    lv_obj_set_style_border_color(footer, col_border, 0);
    lv_obj_set_style_border_side(footer, LV_BORDER_SIDE_TOP, 0);

    _status_dot = lv_obj_create(footer);
    lv_obj_set_size(_status_dot, 8, 8);
    lv_obj_set_pos(_status_dot, 16, 12);
    base_obj(_status_dot);
    lv_obj_set_style_radius(_status_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(_status_dot, col_green, 0);

    make_label(footer, "SYSTEM:", FONT_TINY, col_dim);
    lv_obj_set_pos(lv_obj_get_child(footer, -1), 32, 10);
    _status_system = make_label(footer, "ONLINE", FONT_TINY, col_blue_soft);
    lv_obj_set_pos(_status_system, 92, 10);

    make_label(footer, "LOC:", FONT_TINY, col_dim);
    lv_obj_set_pos(lv_obj_get_child(footer, -1), 172, 10);
    _status_location = make_label(footer, "-", FONT_TINY, col_blue_soft);
    lv_obj_set_width(_status_location, 162);
    lv_label_set_long_mode(_status_location, LV_LABEL_LONG_CLIP);
    lv_obj_set_pos(_status_location, 208, 10);

    make_label(footer, "SAMPLE:", FONT_TINY, col_dim);
    lv_obj_set_pos(lv_obj_get_child(footer, -1), 382, 10);
    _status_sample = make_label(footer, "30s", FONT_TINY, col_blue_soft);
    lv_obj_set_pos(_status_sample, 442, 10);

    make_label(footer, "WIFI:", FONT_TINY, col_dim);
    lv_obj_set_pos(lv_obj_get_child(footer, -1), 582, 10);
    _footer_wifi = make_label(footer, "-", FONT_TINY, col_green);
    lv_obj_set_pos(_footer_wifi, 626, 10);

    make_label(footer, "UPTIME:", FONT_TINY, col_dim);
    lv_obj_set_pos(lv_obj_get_child(footer, -1), 680, 10);
    _footer_uptime = make_label(footer, "-", FONT_TINY, col_blue_soft);
    lv_obj_set_pos(_footer_uptime, 738, 10);
}

// ── Update ───────────────────────────────────────────────────────────────────
void ui_dashboard_set_sample_rate(int sample_rate_sec) {
    if (sample_rate_sec > 0) {
        chart_sample_rate_sec = sample_rate_sec;
        char sample_text[12];
        snprintf(sample_text, sizeof(sample_text), "%ds", sample_rate_sec);
        set_text(_status_sample, sample_text);
    }
}

// Wx Adj / Deficit sub-line under the Runtime stat. Only shown when
// auto-adjust is globally on AND this run's minutes were actually derived
// from it: scheduled zones and manual PROGRAM runs, not manual ZONE runs
// (which use exactly the minutes picked, bypassing weather adjustment
// entirely -- see Master's startManualZoneRun()). Compact format (no "Wx
// Adj"/"Deficit" words) -- this card's ~83px inner width at 12px font can't
// fit the fuller "Wx Adj xx% : Deficit xxx mm" text the web pages use.
static void set_runtime_wx(bool show, float pct, float deficit_mm) {
    if (!_runtime_wx_value) return;
    if (!show) { set_text(_runtime_wx_value, ""); return; }
    char wx_text[32];
    snprintf(wx_text, sizeof(wx_text), "%d%% : %.1fmm", (int)lroundf(pct), deficit_mm);
    set_text(_runtime_wx_value, wx_text);
}

static void render_runtime_tiles(const SensorData& d) {
    char runtime_text[48];
    snprintf(runtime_text, sizeof(runtime_text), "%sm", d.run.length() ? d.run.c_str() : "-");
    set_text(_runtime_value, runtime_text);
    set_text(_ctrl_value, d.remaining.length() ? d.remaining.c_str() : "-");

    bool has_active_zone = d.zoneNumber.length() && d.zoneNumber != "0";
    set_runtime_wx(has_active_zone && d.weatherAutoAdjustEnabled, d.weatherAdjustPct, d.deficitMm);
}

static void render_zone_card(const SensorData& d) {
    bool has_active_zone = d.zoneNumber.length() && d.zoneNumber != "0";

    // Not "&& d.allOff": allOff is a pressure-recovery heuristic that reads
    // "not off" for hours into a normal idle decay cycle on this system, so
    // requiring it here left the idle panel hidden (and this card showing
    // stale zone data) for most of every idle period.
    if (!has_active_zone) {
        set_hidden(_zone_card, true);
        set_hidden(_idle_panel, false);
        return;
    }

    set_hidden(_zone_card, false);
    set_hidden(_idle_panel, true);

    char zone_name[96];
    snprintf(zone_name, sizeof(zone_name), "ZONE %s - %s", d.zoneNumber.c_str(), d.zoneName.c_str());
    set_text(_zone_name_lbl, zone_name);

    char zone_ctrl[96];
    snprintf(zone_ctrl, sizeof(zone_ctrl), "CONTROLLER - %s",
             d.controller.length() ? d.controller.c_str() : "-");
    set_text(_zone_ctrl_lbl, zone_ctrl);

    char zone_start[96];
    snprintf(zone_start, sizeof(zone_start), "START - %s",
             d.start.length() ? d.start.c_str() : "-");
    set_text(_zone_start_lbl, zone_start);

    char zone_run[48];
    snprintf(zone_run, sizeof(zone_run), "RUN - %sm",
             d.run.length() ? d.run.c_str() : "-");
    set_text(_zone_run_lbl, zone_run);

    String expanded_days = expand_days(d.days);
    char days_meta[96];
    snprintf(days_meta, sizeof(days_meta), "DAYS - %s", expanded_days.c_str());
    set_text(_zone_days_lbl, days_meta);
}

void ui_dashboard_update(const SensorData& d) {
    if (!_psi_label) return;
    _last_sensor = d;

    if (first_update_ms == 0) {
        first_update_ms = millis();
    }

    static bool has_last_psi_level = false;
    static PsiLevel last_psi_level = PsiLevel::PSI_OK;
    static int last_arc_value = -1;

    char psi_text[16];
    format_one_decimal(psi_text, sizeof(psi_text), d.psi);
    set_text(_psi_label, psi_text);

    PsiLevel current_psi_level = psiLevel(d.psi);
    lv_color_t psi_col = psi_status_color(d.psi);
    if (!has_last_psi_level || current_psi_level != last_psi_level) {
        lv_obj_set_style_text_color(_psi_label, psi_col, 0);
        lv_obj_set_style_arc_color(_gauge_arc, psi_col, LV_PART_INDICATOR);
        last_psi_level = current_psi_level;
        has_last_psi_level = true;
    }

    int arc_value = (int)lroundf(fmaxf(0.0f, fminf(100.0f, d.psi)));
    if (arc_value != last_arc_value) {
        lv_arc_set_value(_gauge_arc, arc_value);
        last_arc_value = arc_value;
    }

    set_text(_status_location, d.location.c_str());
    set_text(_status_system, "ONLINE");
    set_text(_footer_wifi, "OK");

    uint32_t uptime = (millis() - first_update_ms) / 1000;
    char up[20];
    snprintf(up, sizeof(up), "%02lu:%02lu", (unsigned long)(uptime / 60), (unsigned long)(uptime % 60));
    set_text(_footer_uptime, up);

    char avg_text[16];
    format_one_decimal(avg_text, sizeof(avg_text), d.zoneAvgPsi > 0.0f ? d.zoneAvgPsi : d.psi);
    set_text(_avg_value, avg_text);

    static bool has_last_status = false;
    static String last_status;
    String status_text = d.status.length() ? d.status : psi_status_text(d.psi);
    if (!has_last_status || status_text != last_status) {
        lv_color_t status_col = d.status.length() ? master_status_color(d.status) : psi_status_color(d.psi);
        lv_obj_set_style_text_color(_status_value, status_col, 0);
        last_status = status_text;
        has_last_status = true;
    }
    set_text(_status_value, status_text.c_str());

    if (!_manual_active) render_runtime_tiles(d);

    bool has_active_zone = d.zoneNumber.length() && d.zoneNumber != "0";

    if (_chart && _chart_series && _chart_alert_series) {
        static bool has_last_zone_key = false;
        static String last_zone_key;

        update_chart_axis_times(d.time);
        lv_coord_t chart_psi = (lv_coord_t)lroundf(fmaxf(0.0f, fminf(CHART_MAX_PSI, d.psi)));
        add_chart_sample(chart_psi, zoneDeviationAlert(d));

        age_zone_change_markers();

        String zone_key = _manual_active ? _manual_key : (has_active_zone ? d.zoneNumber : "OFF");
        if (!has_last_zone_key) {
            last_zone_key = zone_key;
            has_last_zone_key = true;
        } else if (zone_key != last_zone_key) {
            add_zone_change_marker();
            last_zone_key = zone_key;
        }
    }

    if (!_manual_active) render_zone_card(d);
}

void ui_dashboard_update_manual(const ManualStatusData& data) {
    if (!_zone_card) return;

    const ManualRun* show = nullptr;
    for (const auto& r : data.runs) if (r.isProgram) { show = &r; break; }
    if (!show && !data.runs.empty()) show = &data.runs[0];

    _manual_active = (show != nullptr);
    if (!show) {
        _manual_key = "";
        render_runtime_tiles(_last_sensor);
        render_zone_card(_last_sensor);
        return;
    }

    // Prefixed so a manual run is never mistaken for a same-numbered scheduled
    // zone by the chart's zone-change-marker detection in ui_dashboard_update().
    _manual_key = show->isProgram
        ? (String("MANUAL:PROGRAM:") + show->programLetter)
        : (String("MANUAL:") + show->controller + ":" + String(show->relay));

    set_hidden(_zone_card, false);
    set_hidden(_idle_panel, true);

    char runtime_text[16];
    snprintf(runtime_text, sizeof(runtime_text), "%dm", show->totalRunMinutes);
    set_text(_runtime_value, runtime_text);
    set_runtime_wx(show->isProgram && data.weatherAutoAdjustEnabled, show->weatherAdjustPct, show->deficitMm);

    char remaining_text[16];
    snprintf(remaining_text, sizeof(remaining_text), "%dm %02ds",
             show->remainingSec / 60, show->remainingSec % 60);
    set_text(_ctrl_value, remaining_text);

    char zone_name[64];
    if (show->isProgram)
        snprintf(zone_name, sizeof(zone_name), "PROGRAM %s - MANUAL RUN", show->programLetter.c_str());
    else
        snprintf(zone_name, sizeof(zone_name), "ZONE %d - MANUAL RUN", show->relay);
    set_text(_zone_name_lbl, zone_name);

    char zone_ctrl[64];
    snprintf(zone_ctrl, sizeof(zone_ctrl), "CONTROLLER - %s", show->controller.c_str());
    set_text(_zone_ctrl_lbl, zone_ctrl);

    char zone_relay[64];
    snprintf(zone_relay, sizeof(zone_relay), "RELAY - %d", show->relay);
    set_text(_zone_start_lbl, zone_relay);

    char zone_run[48];
    snprintf(zone_run, sizeof(zone_run), "RUN - %dm", show->totalRunMinutes);
    set_text(_zone_run_lbl, zone_run);

    set_text(_zone_days_lbl, "MANUAL");
}
