#include "ui_map.h"
#include "ui_map_vectors.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static lv_obj_t* _zone_value      = nullptr;
static lv_obj_t* _controller_value = nullptr;
static lv_obj_t* _run_value       = nullptr;
static lv_obj_t* _remaining_value = nullptr;
static lv_obj_t* _pressure_value  = nullptr;
static lv_obj_t* _zone_name_value = nullptr;
static lv_obj_t* _map_viewport    = nullptr;
static lv_obj_t* _map_view        = nullptr;
static lv_obj_t* _coverage_objs[MAP_CIRCLE_COUNT] = {nullptr};
static String _active_map_key;

// Viewport is sized bigger than the 620x352 vector space (freed up by narrowing
// the left status rail), so all map content is drawn at MAP_BASE_SCALE to fill
// it. When a yard zone is active, apply_map_zoom() fits+pans to the actual
// bounding box of all yard-tagged geometry (computed once at startup), rather
// than assuming yard content sits in a fixed quadrant.
static constexpr lv_coord_t MAP_VIEWPORT_X = 130;
static constexpr lv_coord_t MAP_VIEWPORT_Y = 6;
static constexpr lv_coord_t MAP_VIEWPORT_WIDTH = 662;
static constexpr lv_coord_t MAP_VIEWPORT_HEIGHT = 376;
static const float MAP_BASE_SCALE = (float)MAP_VIEWPORT_WIDTH / MAP_VECTOR_WIDTH;
static constexpr float MAP_YARD_VIEW_PADDING = 6.0f;  // vector-space units of margin around yard bbox
static float _map_scale = MAP_BASE_SCALE;
// Vector-space point that maps to the viewport's top-left corner (0,0) — not
// a center pan. Anchoring top-left keeps any leftover slack (from the bbox's
// aspect ratio not matching the viewport's) on the right/bottom instead of
// splitting it symmetrically, which would otherwise visibly recenter content
// that naturally sits left-of-center in the full map.
static float _map_anchor_x = 0.0f;
static float _map_anchor_y = 0.0f;

static SensorData _last_sensor;
static bool _manual_active = false;

static int16_t _yard_min_x = 0, _yard_min_y = 0, _yard_max_x = 0, _yard_max_y = 0;
static bool _yard_bbox_ready = false;

static lv_color_t col_page;
static lv_color_t col_shell;
static lv_color_t col_panel;
static lv_color_t col_border;
static lv_color_t col_blue;
static lv_color_t col_blue_soft;
static lv_color_t col_text;
static lv_color_t col_dim;
static lv_color_t col_green;
static lv_color_t col_red;

static const lv_font_t* FONT_TINY = &lv_font_montserrat_12;

static void init_palette() {
    col_page      = lv_color_hex(0x0F1419);
    col_shell     = lv_color_hex(0x151F2A);
    col_panel     = lv_color_hex(0x17202B);
    col_border    = lv_color_hex(0x2A3F54);
    col_blue      = lv_color_hex(0x0D6EFD);
    col_blue_soft = lv_color_hex(0x60A5FA);
    col_text      = lv_color_hex(0xE8F4FD);
    col_dim       = lv_color_hex(0x8AB0CA);
    col_green     = lv_color_hex(0x22C55E);
    col_red       = lv_color_hex(0xEF4444);
}

static void base_obj(lv_obj_t* obj) {
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(obj, LV_SCROLLBAR_MODE_OFF);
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
}

static lv_obj_t* make_label(lv_obj_t* parent, const char* text, const lv_font_t* font, lv_color_t color) {
    lv_obj_t* label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, color, 0);
    lv_obj_set_style_text_letter_space(label, 0, 0);
    return label;
}

static void set_text(lv_obj_t* obj, const char* text) {
    if (!obj) return;

    const char* next = text && text[0] ? text : "-";
    const char* current = lv_label_get_text(obj);
    if (!current || strcmp(current, next) != 0) {
        lv_label_set_text(obj, next);
    }
}

static lv_obj_t* make_stat(lv_obj_t* parent, const char* label, lv_coord_t x, lv_coord_t y, lv_coord_t w,
                            const lv_font_t* value_font = &lv_font_montserrat_16) {
    lv_obj_t* card = lv_obj_create(parent);
    lv_obj_set_size(card, w, 58);
    lv_obj_set_pos(card, x, y);
    style_panel(card, 7);
    lv_obj_set_style_pad_all(card, 8, 0);

    lv_obj_t* caption = make_label(card, label, FONT_TINY, col_dim);
    lv_label_set_long_mode(caption, LV_LABEL_LONG_CLIP);
    lv_obj_set_width(caption, w - 16);
    lv_obj_set_pos(caption, 0, 0);

    lv_obj_t* value = make_label(card, "-", value_font, col_text);
    lv_label_set_long_mode(value, LV_LABEL_LONG_DOT);
    lv_obj_set_width(value, w - 16);
    lv_obj_set_pos(value, 0, 20);
    return value;
}

static void format_one_decimal(char* out, size_t out_len, float value) {
    int scaled = (int)lroundf(value * 10.0f);
    int whole = scaled / 10;
    int frac = abs(scaled % 10);
    snprintf(out, out_len, "%d.%d", whole, frac);
}

static String upper_copy(const String& value) {
    String copy = value;
    copy.toUpperCase();
    return copy;
}

static String normalize_controller(const String& controller) {
    String c = controller;
    c.toLowerCase();
    c.trim();
    if (c.indexOf("yard") >= 0) c = "yard";
    if (c.indexOf("field") >= 0) c = "field";
    return c;
}

static String fallback_map_key(const SensorData& d) {
    if (d.mapKey.length()) return d.mapKey;
    if (!d.controller.length() || !d.zoneNumber.length() || d.zoneNumber == "0") return "-";

    return normalize_controller(d.controller) + ":" + d.zoneNumber;
}

static String manual_map_key(const ManualRun& r) {
    if (!r.controller.length()) return "-";
    return normalize_controller(r.controller) + ":" + String(r.relay);
}

static String normalize_map_key(const String& key) {
    String normalized = key;
    normalized.trim();
    normalized.toLowerCase();
    return normalized;
}

static void build_map_vectors() {
    if (!_map_view) return;

    for (uint16_t i = 0; i < MAP_CIRCLE_COUNT; ++i) {
        const MapCircleDef& c = MAP_CIRCLES[i];
        const lv_coord_t d = LV_MAX((lv_coord_t)lroundf(c.r * 2 * _map_scale), 3);
        lv_obj_t* circle = lv_obj_create(_map_view);
        lv_obj_set_size(circle, d, d);
        lv_obj_set_pos(circle, (lv_coord_t)lroundf(c.x * _map_scale) - d / 2, (lv_coord_t)lroundf(c.y * _map_scale) - d / 2);
        base_obj(circle);
        lv_obj_set_style_radius(circle, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(circle, lv_color_hex(c.dim_color), 0);
        lv_obj_set_style_bg_opa(circle, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(circle, 1, 0);
        lv_obj_set_style_border_color(circle, lv_color_hex(c.dim_color), 0);
        lv_obj_set_style_border_opa(circle, LV_OPA_50, 0);
        lv_obj_clear_flag(circle, LV_OBJ_FLAG_CLICKABLE);
        _coverage_objs[i] = circle;
    }
}

static void map_draw_cb(lv_event_t* e) {
    lv_obj_t* obj = (lv_obj_t*)lv_event_get_target(e);
    lv_draw_ctx_t* draw_ctx = lv_event_get_draw_ctx(e);
    if (!obj || !draw_ctx) return;

    lv_area_t coords;
    lv_obj_get_coords(obj, &coords);

    lv_draw_line_dsc_t line_dsc;
    lv_draw_line_dsc_init(&line_dsc);
    line_dsc.width = 1;
    line_dsc.opa = LV_OPA_70;
    line_dsc.round_start = 1;
    line_dsc.round_end = 1;

    for (uint16_t i = 0; i < MAP_LINE_COUNT; ++i) {
        line_dsc.color = lv_color_hex(MAP_LINES[i].color);
        lv_point_t p1 = {
            (lv_coord_t)(coords.x1 + lroundf(MAP_LINES[i].x1 * _map_scale)),
            (lv_coord_t)(coords.y1 + lroundf(MAP_LINES[i].y1 * _map_scale))
        };
        lv_point_t p2 = {
            (lv_coord_t)(coords.x1 + lroundf(MAP_LINES[i].x2 * _map_scale)),
            (lv_coord_t)(coords.y1 + lroundf(MAP_LINES[i].y2 * _map_scale))
        };
        lv_draw_line(draw_ctx, &line_dsc, &p1, &p2);
    }

    // Coverage zone shapes are pre-triangulated (LVGL's polygon fill only supports
    // convex input). Only the active zone's triangles are drawn — many zones'
    // shapes overlap on the map, so even a dim "always visible" fill compounds
    // across overlapping triangles and ends up looking highlighted at rest.
    if (_active_map_key.length() == 0) return;

    lv_draw_rect_dsc_t poly_dsc;
    lv_draw_rect_dsc_init(&poly_dsc);
    poly_dsc.border_width = 0;
    poly_dsc.bg_opa = LV_OPA_70;

    for (uint16_t i = 0; i < MAP_POLYGON_COUNT; ++i) {
        const MapPolygonDef& poly = MAP_POLYGONS[i];
        if (strcmp(poly.key, _active_map_key.c_str()) != 0) continue;

        poly_dsc.bg_color = lv_color_hex(poly.color);

        lv_point_t pts[3];
        for (uint8_t k = 0; k < 3; ++k) {
            const MapPoint& p = MAP_POLY_POINTS[poly.point_offset + k];
            pts[k].x = (lv_coord_t)(coords.x1 + lroundf(p.x * _map_scale));
            pts[k].y = (lv_coord_t)(coords.y1 + lroundf(p.y * _map_scale));
        }
        lv_draw_triangle(draw_ctx, &poly_dsc, pts);
    }
}

static void compute_yard_bbox() {
    int16_t min_x = 32767, min_y = 32767, max_x = -32768, max_y = -32768;
    bool found = false;

    for (uint16_t i = 0; i < MAP_CIRCLE_COUNT; ++i) {
        const MapCircleDef& c = MAP_CIRCLES[i];
        if (strncmp(c.key, "yard:", 5) != 0) continue;
        found = true;
        min_x = LV_MIN(min_x, (int16_t)(c.x - c.r));
        max_x = LV_MAX(max_x, (int16_t)(c.x + c.r));
        min_y = LV_MIN(min_y, (int16_t)(c.y - c.r));
        max_y = LV_MAX(max_y, (int16_t)(c.y + c.r));
    }

    for (uint16_t i = 0; i < MAP_POLYGON_COUNT; ++i) {
        const MapPolygonDef& poly = MAP_POLYGONS[i];
        if (strncmp(poly.key, "yard:", 5) != 0) continue;
        found = true;
        for (uint8_t k = 0; k < poly.point_count; ++k) {
            const MapPoint& p = MAP_POLY_POINTS[poly.point_offset + k];
            min_x = LV_MIN(min_x, p.x);
            max_x = LV_MAX(max_x, p.x);
            min_y = LV_MIN(min_y, p.y);
            max_y = LV_MAX(max_y, p.y);
        }
    }

    _yard_bbox_ready = found;
    if (found) {
        _yard_min_x = min_x;
        _yard_max_x = max_x;
        _yard_min_y = min_y;
        _yard_max_y = max_y;
    }
}

static void apply_map_zoom(bool zoom_to_yard) {
    float scale = MAP_BASE_SCALE;
    float anchor_x = 0.0f;
    float anchor_y = 0.0f;

    if (zoom_to_yard && _yard_bbox_ready) {
        const float padded_w = (_yard_max_x - _yard_min_x) + 2 * MAP_YARD_VIEW_PADDING;
        const float padded_h = (_yard_max_y - _yard_min_y) + 2 * MAP_YARD_VIEW_PADDING;
        if (padded_w > 0 && padded_h > 0) {
            scale = LV_MIN((float)MAP_VIEWPORT_WIDTH / padded_w, (float)MAP_VIEWPORT_HEIGHT / padded_h);
            anchor_x = _yard_min_x - MAP_YARD_VIEW_PADDING;
            anchor_y = _yard_min_y - MAP_YARD_VIEW_PADDING;
        }
    }

    if (fabsf(scale - _map_scale) < 0.001f &&
        fabsf(anchor_x - _map_anchor_x) < 0.5f &&
        fabsf(anchor_y - _map_anchor_y) < 0.5f) {
        return;
    }
    _map_scale = scale;
    _map_anchor_x = anchor_x;
    _map_anchor_y = anchor_y;

    lv_obj_set_size(_map_view,
        (lv_coord_t)lroundf(MAP_VECTOR_WIDTH * scale),
        (lv_coord_t)lroundf(MAP_VECTOR_HEIGHT * scale));
    // Position _map_view so vector-space point (anchor_x, anchor_y) lands at the viewport's top-left corner.
    lv_obj_set_pos(_map_view,
        (lv_coord_t)lroundf(-anchor_x * scale),
        (lv_coord_t)lroundf(-anchor_y * scale));

    for (uint16_t i = 0; i < MAP_CIRCLE_COUNT; ++i) {
        lv_obj_t* circle = _coverage_objs[i];
        if (!circle) continue;

        const MapCircleDef& c = MAP_CIRCLES[i];
        const lv_coord_t d = LV_MAX((lv_coord_t)lroundf(c.r * 2 * scale), 3);
        lv_obj_set_size(circle, d, d);
        lv_obj_set_pos(circle,
            (lv_coord_t)lroundf(c.x * scale) - d / 2,
            (lv_coord_t)lroundf(c.y * scale) - d / 2);
    }

    lv_obj_invalidate(_map_view);
}

static void apply_map_highlight(const String& active_key) {
    const String normalized_key = normalize_map_key(active_key);
    if (normalized_key == _active_map_key) return;

    for (uint16_t i = 0; i < MAP_CIRCLE_COUNT; ++i) {
        lv_obj_t* circle = _coverage_objs[i];
        if (!circle) continue;

        const MapCircleDef& c = MAP_CIRCLES[i];
        const bool active = normalized_key.length() && strcmp(c.key, normalized_key.c_str()) == 0;
        lv_obj_set_style_bg_color(circle, lv_color_hex(active ? c.color : c.dim_color), 0);
        lv_obj_set_style_bg_opa(circle, active ? LV_OPA_60 : LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(circle, 1, 0);
        lv_obj_set_style_border_color(circle, lv_color_hex(c.dim_color), 0);
        lv_obj_set_style_border_opa(circle, LV_OPA_50, 0);
        if (active) lv_obj_move_foreground(circle);
    }

    _active_map_key = normalized_key;
    if (_map_view) lv_obj_invalidate(_map_view);
}

void ui_map_build(lv_obj_t* parent) {
    init_palette();
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(parent, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t* body = lv_obj_create(parent);
    lv_obj_set_size(body, 800, 426);
    lv_obj_set_pos(body, 0, 0);
    base_obj(body);
    lv_obj_set_style_bg_color(body, col_page, 0);

    lv_obj_t* rail = lv_obj_create(body);
    lv_obj_set_size(rail, 120, 394);
    lv_obj_set_pos(rail, 4, 10);
    base_obj(rail);
    lv_obj_set_style_bg_opa(rail, LV_OPA_TRANSP, 0);

    _zone_value       = make_stat(rail, "CURRENT ZONE", 0,   0,  120);
    _zone_name_value  = make_stat(rail, "ZONE NAME",    0,  63,  120, FONT_TINY);
    _controller_value = make_stat(rail, "CONTROLLER",   0, 126,  120);
    _run_value        = make_stat(rail, "RUN",          0, 189,  120);
    _remaining_value  = make_stat(rail, "REMAINING",    0, 252,  120);
    _pressure_value   = make_stat(rail, "PRESSURE",     0, 315,  120);

    // _map_viewport is the fixed-size visible window and clips its child;
    // _map_view is resized/repositioned by apply_map_zoom() to zoom/pan within it.
    _map_viewport = lv_obj_create(body);
    lv_obj_set_size(_map_viewport, MAP_VIEWPORT_WIDTH, MAP_VIEWPORT_HEIGHT);
    lv_obj_set_pos(_map_viewport, MAP_VIEWPORT_X, MAP_VIEWPORT_Y);
    base_obj(_map_viewport);
    lv_obj_set_style_bg_opa(_map_viewport, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(_map_viewport, 0, 0);
    lv_obj_set_style_border_color(_map_viewport, col_border, 0);
    lv_obj_set_style_radius(_map_viewport, 0, 0);
    lv_obj_clear_flag(_map_viewport, LV_OBJ_FLAG_SCROLLABLE);

    _map_view = lv_obj_create(_map_viewport);
    lv_obj_set_size(_map_view, MAP_VIEWPORT_WIDTH, MAP_VIEWPORT_HEIGHT);
    lv_obj_set_pos(_map_view, 0, 0);
    base_obj(_map_view);
    lv_obj_set_style_bg_color(_map_view, lv_color_hex(0x101820), 0);
    lv_obj_set_style_bg_opa(_map_view, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(_map_view, 0, 0);
    lv_obj_set_style_border_color(_map_view, col_border, 0);
    lv_obj_set_style_radius(_map_view, 0, 0);
    lv_obj_add_event_cb(_map_view, map_draw_cb, LV_EVENT_DRAW_MAIN, nullptr);
    build_map_vectors();
    compute_yard_bbox();
}

void ui_map_update(const SensorData& d) {
    if (!_zone_value) return;
    _last_sensor = d;
    if (_manual_active) return;

    // zoneNumber alone, not allOff: allOff is a pressure-recovery heuristic
    // on the Master that can read "not off" for hours into a normal idle
    // decay cycle, or stay "off" briefly after a zone starts until pressure
    // actually drops -- zoneNumber reflects the schedule directly.
    const bool active = d.zoneNumber.length() && d.zoneNumber != "0";

    String zone_label = active ? (String("ZONE ") + d.zoneNumber) : "OFF";
    String zone_name = active && d.zoneName.length() ? upper_copy(d.zoneName) : "-";
    String controller = active && d.controller.length() ? upper_copy(d.controller) : "-";
    String run = active && d.run.length() ? (d.run + "m") : "-";
    String remaining = active && d.remaining.length() ? d.remaining : "-";
    String map_key = active ? fallback_map_key(d) : "-";
    String active_key = active ? normalize_map_key(map_key) : "";

    char pressure[24];
    char psi[16];
    format_one_decimal(psi, sizeof(psi), d.psi);
    if (active) {
        snprintf(pressure, sizeof(pressure), "%s PSI", psi);
    } else {
        snprintf(pressure, sizeof(pressure), "-");
    }

    set_text(_zone_value, zone_label.c_str());
    set_text(_zone_name_value, zone_name.c_str());
    set_text(_controller_value, controller.c_str());
    set_text(_run_value, run.c_str());
    set_text(_remaining_value, remaining.c_str());
    set_text(_pressure_value, pressure);

    apply_map_zoom(active_key.startsWith("yard:"));
    apply_map_highlight(active_key);
}

void ui_map_update_manual(const ManualStatusData& data) {
    if (!_zone_value) return;

    const ManualRun* show = nullptr;
    for (const auto& r : data.runs) if (r.isProgram) { show = &r; break; }
    if (!show && !data.runs.empty()) show = &data.runs[0];

    _manual_active = (show != nullptr);
    if (!show) {
        ui_map_update(_last_sensor);
        return;
    }

    String zone_label = show->isProgram ? (String("PROGRAM ") + show->programLetter)
                                         : (String("ZONE ") + String(show->relay));
    String controller = show->controller.length() ? upper_copy(show->controller) : "-";
    String run = String(show->totalRunMinutes) + "m";

    char remaining[16];
    snprintf(remaining, sizeof(remaining), "%dm %02ds", show->remainingSec / 60, show->remainingSec % 60);

    set_text(_zone_value, zone_label.c_str());
    set_text(_zone_name_value, "MANUAL RUN");
    set_text(_controller_value, controller.c_str());
    set_text(_run_value, run.c_str());
    set_text(_remaining_value, remaining);

    String active_key = normalize_map_key(manual_map_key(*show));
    apply_map_zoom(active_key.startsWith("yard:"));
    apply_map_highlight(active_key);
}
