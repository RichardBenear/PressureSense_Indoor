#!/usr/bin/env python3
"""Generate src/ui/ui_map_vectors.h from data/sprinkler_mapVer5.svg + data/zone_mappings.txt.

Run manually whenever the SVG or zone mapping changes; the regenerated header
is committed to git like any other source file (not wired into the
PlatformIO build).

QCAD exports every curve as an already-tessellated M/L polyline (never a
literal SVG arc command), split into multiple disconnected <path> fragments
plus bridging <line> elements per qs:layer. This script stitches those
fragments back into closed loops, then ear-clip triangulates them (LVGL's
software polygon renderer only supports convex polygons) so the on-device
map can render filled zone-coverage shapes, not just circles/lines.
"""
import math
import re
import sys
import xml.etree.ElementTree as ET
from collections import Counter
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
SVG_PATH = REPO_ROOT / "data" / "sprinkler_mapVer6.svg"
MAPPING_PATH = REPO_ROOT / "data" / "zone_mappings.txt"
OUTPUT_PATH = REPO_ROOT / "src" / "ui" / "ui_map_vectors.h"

MAP_VECTOR_WIDTH = 620
MAP_VECTOR_HEIGHT = 352

STITCH_TOLERANCE = 0.02       # SVG user units
DEDUP_TOLERANCE = 0.003       # SVG user units
COLLINEAR_EPS = 1e-5          # normalized cross-product threshold
MIN_TRIANGLE_AREA = 1e-6      # SVG user units^2, filters degenerate slivers
DIM_RATIO = 0.42              # matches the ratio already used in the old header
CIRCLE_APPROX_SIDES = 12      # background <circle> -> N-gon outline of lines
EXCLUDED_BACKGROUND_LAYERS = {"yd_pipes", "yard_pipes", "field_pipes"}  # too visually busy
DIMMED_BACKGROUND_LAYERS = {"yd_heads", "field_heads"}  # very bright/dense, tone down
BACKGROUND_DIM_RATIO = 0.5

QS_LAYER = "{http://qcad.org/namespaces/svg}layer"


# ---------------------------------------------------------------------------
# zone_mappings.txt parsing (ported from the validated data/map.js logic)
# ---------------------------------------------------------------------------

LINE_RE = re.compile(r"^(\w+)\s*-\s*(yard|field)(?:\s+zone)?\s+(\d+)\s*-\s*(.+)$", re.I)


def parse_zone_mappings(text):
    layer_to_key = {}
    section = None
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line:
            continue
        if re.match(r"^yard coverage layer$", line, re.I):
            section = "yard coverage"
            continue
        if re.match(r"^field coverage layer$", line, re.I):
            section = "field coverage"
            continue
        match = LINE_RE.match(line)
        if not match or not section:
            continue
        layer = match.group(1).lower()
        controller = match.group(2).lower()
        zone_number = int(match.group(3))
        layer_to_key[layer] = f"{controller}:{zone_number}"
    return layer_to_key


# ---------------------------------------------------------------------------
# SVG parsing
# ---------------------------------------------------------------------------

def extract_stroke_color(el):
    style = el.get("style") or ""
    m = re.search(r"stroke\s*:\s*(#[0-9a-fA-F]{6})", style)
    if m:
        return m.group(1).lower()
    stroke_attr = el.get("stroke")
    if stroke_attr and stroke_attr.lower() != "none":
        return stroke_attr.lower()
    return None


def parse_path_d(d):
    tokens = re.findall(r"[MLZ]|[-\d.]+,[-\d.]+", d)
    points = []
    for tok in tokens:
        if tok in ("M", "L", "Z"):
            continue
        x_str, y_str = tok.split(",")
        points.append((float(x_str), float(y_str)))
    return points


def parse_svg():
    tree = ET.parse(SVG_PATH)
    root = tree.getroot()
    vb_x, vb_y, vb_w, vb_h = (float(v) for v in root.get("viewBox").split())

    layers = {}  # layer name (lower) -> {"circle": [...], "fragment": [...]}
    for el in root.iter():
        tag = el.tag.split("}")[-1]
        if tag not in ("circle", "line", "path"):
            continue
        layer = el.get(QS_LAYER)
        if not layer:
            continue
        layer = layer.lower()
        color = extract_stroke_color(el)
        bucket = layers.setdefault(layer, {"circle": [], "fragment": []})

        if tag == "circle":
            bucket["circle"].append((
                float(el.get("cx")), float(el.get("cy")), float(el.get("r")), color
            ))
        elif tag == "line":
            bucket["fragment"].append({
                "points": [
                    (float(el.get("x1")), float(el.get("y1"))),
                    (float(el.get("x2")), float(el.get("y2"))),
                ],
                "color": color,
            })
        elif tag == "path":
            pts = parse_path_d(el.get("d") or "")
            if len(pts) >= 2:
                bucket["fragment"].append({"points": pts, "color": color})

    return vb_x, vb_y, vb_w, vb_h, layers


# ---------------------------------------------------------------------------
# Coordinate transform: actual content bounding box -> fixed canvas
# ---------------------------------------------------------------------------

def compute_content_bbox(layers):
    """The SVG's declared viewBox often has extra margin that doesn't tightly
    bound the actual geometry (confirmed: ~38 of 352 units of wasted vertical
    space in a prior export). Deriving the transform from the real bounding
    box of all parsed shapes instead uses the full canvas and keeps the
    on-device zoom-to-bbox logic (see ui_map.cpp) accurate."""
    xs, ys = [], []
    for bucket in layers.values():
        for cx, cy, r, _color in bucket["circle"]:
            xs += [cx - r, cx + r]
            ys += [cy - r, cy + r]
        for frag in bucket["fragment"]:
            for x, y in frag["points"]:
                xs.append(x)
                ys.append(y)
    return min(xs), min(ys), max(xs) - min(xs), max(ys) - min(ys)


def make_transform(vb_x, vb_y, vb_w, vb_h):
    scale = min(MAP_VECTOR_WIDTH / vb_w, MAP_VECTOR_HEIGHT / vb_h)
    offset_x = (MAP_VECTOR_WIDTH - vb_w * scale) / 2.0
    offset_y = (MAP_VECTOR_HEIGHT - vb_h * scale) / 2.0

    def transform(x, y):
        return (x - vb_x) * scale + offset_x, (y - vb_y) * scale + offset_y

    return transform, scale


# ---------------------------------------------------------------------------
# Fragment stitching
# ---------------------------------------------------------------------------

def dist(a, b):
    return math.hypot(a[0] - b[0], a[1] - b[1])


def stitch_chains(fragments, tol):
    chains = [list(f) for f in fragments]
    merged_any = True
    while merged_any:
        merged_any = False
        n = len(chains)
        for i in range(n):
            if chains[i] is None:
                continue
            ci = chains[i]
            if len(ci) > 2 and dist(ci[0], ci[-1]) <= tol:
                continue  # already closed, don't extend further
            for j in range(n):
                if i == j or chains[j] is None:
                    continue
                cj = chains[j]
                candidates = [
                    (dist(ci[-1], cj[0]), "end_start"),
                    (dist(ci[-1], cj[-1]), "end_end"),
                    (dist(ci[0], cj[0]), "start_start"),
                    (dist(ci[0], cj[-1]), "start_end"),
                ]
                candidates.sort(key=lambda c: c[0])
                best_d, kind = candidates[0]
                if best_d > tol:
                    continue
                if kind == "end_start":
                    new_chain = ci + cj[1:]
                elif kind == "end_end":
                    new_chain = ci + list(reversed(cj))[1:]
                elif kind == "start_start":
                    new_chain = list(reversed(ci))[:-1] + cj
                else:  # start_end
                    new_chain = cj + ci[1:]
                chains[i] = new_chain
                chains[j] = None
                merged_any = True
                break
            if merged_any:
                break
        chains = [c for c in chains if c is not None]
    return chains


def finalize_closed_chains(chains, tol, warnings, layer_name):
    closed = []
    for chain in chains:
        if len(chain) < 3:
            warnings.append(f"{layer_name}: fragment with only {len(chain)} point(s), skipped")
            continue
        gap = dist(chain[0], chain[-1])
        if gap > tol:
            warnings.append(
                f"{layer_name}: unclosed chain of {len(chain)} pts, gap={gap:.4f} svg units, skipped"
            )
            continue
        poly = chain[:-1]
        if len(poly) >= 3:
            closed.append(poly)
        else:
            warnings.append(f"{layer_name}: degenerate closed chain, skipped")
    return closed


# ---------------------------------------------------------------------------
# Point pruning (near-duplicate + near-collinear)
# ---------------------------------------------------------------------------

def prune_points(points, dedup_tol, collinear_eps):
    if len(points) < 3:
        return points

    pruned = []
    for p in points:
        if not pruned or dist(pruned[-1], p) > dedup_tol:
            pruned.append(p)
    if len(pruned) > 1 and dist(pruned[0], pruned[-1]) <= dedup_tol:
        pruned.pop()
    if len(pruned) < 3:
        return pruned

    changed = True
    while changed and len(pruned) > 3:
        changed = False
        result = []
        n = len(pruned)
        for i in range(n):
            a = pruned[(i - 1) % n]
            b = pruned[i]
            c = pruned[(i + 1) % n]
            ux, uy = b[0] - a[0], b[1] - a[1]
            vx, vy = c[0] - b[0], c[1] - b[1]
            cross = ux * vy - uy * vx
            norm = math.hypot(ux, uy) * math.hypot(vx, vy)
            if norm > 1e-12 and abs(cross) / norm < collinear_eps:
                changed = True
                continue  # drop b, it's collinear with its neighbors
            result.append(b)
        pruned = result
    return pruned


# ---------------------------------------------------------------------------
# Ear-clip triangulation
# ---------------------------------------------------------------------------

def signed_area(poly):
    area = 0.0
    n = len(poly)
    for i in range(n):
        x1, y1 = poly[i]
        x2, y2 = poly[(i + 1) % n]
        area += x1 * y2 - x2 * y1
    return area / 2.0


def cross_z(a, b, c):
    return (b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0])


def point_in_triangle(p, a, b, c, eps=1e-7):
    def cross(o, p1, p2):
        return (p1[0] - o[0]) * (p2[1] - o[1]) - (p1[1] - o[1]) * (p2[0] - o[0])

    d1, d2, d3 = cross(a, b, p), cross(b, c, p), cross(c, a, p)
    has_neg = d1 < -eps or d2 < -eps or d3 < -eps
    has_pos = d1 > eps or d2 > eps or d3 > eps
    return not (has_neg and has_pos)


def ear_clip(poly, eps=1e-7):
    pts = list(poly)
    if signed_area(pts) < 0:
        pts.reverse()

    idx = list(range(len(pts)))
    triangles = []
    guard, max_guard = 0, len(pts) * len(pts) + 10

    while len(idx) > 3 and guard < max_guard:
        guard += 1
        ear_found = False
        n = len(idx)
        for i in range(n):
            i_prev, i_cur, i_next = idx[(i - 1) % n], idx[i], idx[(i + 1) % n]
            a, b, c = pts[i_prev], pts[i_cur], pts[i_next]
            if cross_z(a, b, c) <= eps:
                continue  # reflex or degenerate
            if any(
                k not in (i_prev, i_cur, i_next) and point_in_triangle(pts[k], a, b, c)
                for k in idx
            ):
                continue
            triangles.append((a, b, c))
            idx.pop(i)
            ear_found = True
            break
        if not ear_found:
            break

    leftover = [pts[i] for i in idx]
    if len(leftover) == 3:
        triangles.append((leftover[0], leftover[1], leftover[2]))
        leftover = []
    return triangles, leftover


def fan_triangulate(points):
    if len(points) < 3:
        return []
    p0 = points[0]
    return [(p0, points[i], points[i + 1]) for i in range(1, len(points) - 1)]


def triangle_area(t):
    (x1, y1), (x2, y2), (x3, y3) = t
    return abs((x2 - x1) * (y3 - y1) - (x3 - x1) * (y2 - y1)) / 2.0


# ---------------------------------------------------------------------------
# Color helpers
# ---------------------------------------------------------------------------

def hex_to_rgb(hex_color):
    h = hex_color.lstrip("#")
    return int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)


def rgb_to_int(r, g, b):
    return (r << 16) | (g << 8) | b


def dim_of(hex_color):
    r, g, b = hex_to_rgb(hex_color)
    return rgb_to_int(round(r * DIM_RATIO), round(g * DIM_RATIO), round(b * DIM_RATIO))


def dim_hex(hex_color, ratio):
    r, g, b = hex_to_rgb(hex_color)
    return "#{:02x}{:02x}{:02x}".format(round(r * ratio), round(g * ratio), round(b * ratio))


def mode_color(colors):
    colors = [c for c in colors if c]
    if not colors:
        return "#7f7f7f"
    return Counter(colors).most_common(1)[0][0]


# ---------------------------------------------------------------------------
# Main generation
# ---------------------------------------------------------------------------

def main():
    warnings = []

    layer_to_key = parse_zone_mappings(MAPPING_PATH.read_text(encoding="utf-8"))
    _vb_x, _vb_y, _vb_w, _vb_h, layers = parse_svg()
    content_x, content_y, content_w, content_h = compute_content_bbox(layers)
    transform, scale = make_transform(content_x, content_y, content_w, content_h)

    missing_layers = [layer for layer in layer_to_key if layer not in layers]
    for layer in missing_layers:
        warnings.append(f"mapped layer '{layer}' not found in SVG (key {layer_to_key[layer]})")

    # --- circles: real <circle> elements in coverage layers -> MapCircleDef ---
    key_colors = {}  # key -> list of stroke colors (for mode color per zone)
    for layer, key in layer_to_key.items():
        bucket = layers.get(layer)
        if not bucket:
            continue
        for cx, cy, r, color in bucket["circle"]:
            key_colors.setdefault(key, []).append(color)
        for frag in bucket["fragment"]:
            key_colors.setdefault(key, []).append(frag["color"])

    key_color = {key: mode_color(colors) for key, colors in key_colors.items()}
    key_dim = {key: dim_of(color) for key, color in key_color.items()}

    circles = []  # (x, y, r, key)
    for layer, key in layer_to_key.items():
        bucket = layers.get(layer)
        if not bucket:
            continue
        for cx, cy, r, _color in bucket["circle"]:
            px, py = transform(cx, cy)
            circles.append((round(px), round(py), max(1, round(r * scale)), key))

    # --- polygons: stitch + triangulate path/line fragments per coverage layer ---
    poly_points = []  # flat MapPoint pool
    polygons = []     # (point_offset, point_count, key)

    for layer, key in sorted(layer_to_key.items()):
        bucket = layers.get(layer)
        if not bucket or not bucket["fragment"]:
            continue

        raw_fragments = [f["points"] for f in bucket["fragment"]]
        chains = stitch_chains(raw_fragments, STITCH_TOLERANCE)
        closed = finalize_closed_chains(chains, STITCH_TOLERANCE, warnings, layer)

        for shape in closed:
            pruned = prune_points(shape, DEDUP_TOLERANCE, COLLINEAR_EPS)
            if len(pruned) < 3:
                warnings.append(f"{layer}: shape collapsed to <3 points after pruning, skipped")
                continue

            triangles, leftover = ear_clip(pruned)
            if leftover:
                warnings.append(
                    f"{layer}: ear-clip left {len(leftover)} vertex(es), using fan fallback"
                )
                triangles.extend(fan_triangulate(leftover))

            for tri in triangles:
                if triangle_area(tri) < MIN_TRIANGLE_AREA:
                    continue
                offset = len(poly_points)
                for (x, y) in tri:
                    px, py = transform(x, y)
                    poly_points.append((round(px), round(py)))
                polygons.append((offset, 3, key))

    # --- background: 14 non-coverage layers -> flattened MapLineDef entries ---
    background_lines = []  # (x1, y1, x2, y2, color)
    for layer, bucket in layers.items():
        if layer in layer_to_key or layer in EXCLUDED_BACKGROUND_LAYERS:
            continue
        dim_layer = layer in DIMMED_BACKGROUND_LAYERS
        for cx, cy, r, color in bucket["circle"]:
            if not color:
                continue
            line_color = dim_hex(color, BACKGROUND_DIM_RATIO) if dim_layer else color
            pts = [
                (cx + r * math.cos(2 * math.pi * i / CIRCLE_APPROX_SIDES),
                 cy + r * math.sin(2 * math.pi * i / CIRCLE_APPROX_SIDES))
                for i in range(CIRCLE_APPROX_SIDES)
            ]
            for i in range(len(pts)):
                background_lines.append((pts[i], pts[(i + 1) % len(pts)], line_color))
        for frag in bucket["fragment"]:
            color = frag["color"]
            if not color:
                continue
            line_color = dim_hex(color, BACKGROUND_DIM_RATIO) if dim_layer else color
            pts = frag["points"]
            for i in range(len(pts) - 1):
                background_lines.append((pts[i], pts[i + 1], line_color))

    background_lines_px = []
    for (x1, y1), (x2, y2), color in background_lines:
        px1, py1 = transform(x1, y1)
        px2, py2 = transform(x2, y2)
        background_lines_px.append((round(px1), round(py1), round(px2), round(py2), color))

    # --- self-checks ---
    all_keys = set(layer_to_key.values())
    for _o, _c, key in polygons:
        assert key in all_keys, f"polygon key {key} not in parsed zone set"
    for _x, _y, _r, key in circles:
        assert key in all_keys, f"circle key {key} not in parsed zone set"
    for offset, count, _key in polygons:
        assert offset + count <= len(poly_points), "polygon point range out of bounds"

    field9_layers = {layer for layer, key in layer_to_key.items() if key == "field:9"}
    assert field9_layers == {"f_cov_8", "f_cov_9"}, f"unexpected layers for field:9: {field9_layers}"
    yard5_layers = {layer for layer, key in layer_to_key.items() if key == "yard:5"}
    assert yard5_layers == {"yd_cov_pool_east", "yd_cov_pool_west"}, f"unexpected layers for yard:5: {yard5_layers}"

    write_header(circles, background_lines_px, poly_points, polygons, key_color, key_dim)

    print(f"Parsed {len(layer_to_key)} zone-layer mappings -> {len(all_keys)} zone keys")
    print(f"Coverage circles: {len(circles)}")
    print(f"Coverage polygons (triangles): {len(polygons)}  (point pool: {len(poly_points)})")
    print(f"Background lines: {len(background_lines_px)}  (excluded layers: {sorted(EXCLUDED_BACKGROUND_LAYERS & layers.keys())})")
    if warnings:
        print(f"\n{len(warnings)} warning(s):")
        for w in warnings:
            print(f"  - {w}")
    print(f"\nWrote {OUTPUT_PATH.relative_to(REPO_ROOT)}")


def write_header(circles, background_lines, poly_points, polygons, key_color, key_dim):
    lines = []
    lines.append("#pragma once")
    lines.append("// AUTO-GENERATED by tools/generate_map_vectors.py from")
    lines.append("// data/sprinkler_mapVer5.svg + data/zone_mappings.txt — do not edit by hand.")
    lines.append("#include <stdint.h>")
    lines.append("")
    lines.append("struct MapPoint { int16_t x; int16_t y; };")
    lines.append("struct MapCircleDef { int16_t x; int16_t y; int16_t r; uint32_t color; uint32_t dim_color; const char* key; };")
    lines.append("struct MapLineDef { int16_t x1; int16_t y1; int16_t x2; int16_t y2; uint32_t color; };")
    lines.append("struct MapPolygonDef { uint16_t point_offset; uint8_t point_count; uint32_t color; uint32_t dim_color; const char* key; };")
    lines.append("")
    lines.append(f"static constexpr int16_t MAP_VECTOR_WIDTH = {MAP_VECTOR_WIDTH};")
    lines.append(f"static constexpr int16_t MAP_VECTOR_HEIGHT = {MAP_VECTOR_HEIGHT};")
    lines.append(f"static constexpr uint16_t MAP_CIRCLE_COUNT = {len(circles)};")
    lines.append(f"static constexpr uint16_t MAP_LINE_COUNT = {len(background_lines)};")
    lines.append(f"static constexpr uint16_t MAP_POLY_POINT_COUNT = {len(poly_points)};")
    lines.append(f"static constexpr uint16_t MAP_POLYGON_COUNT = {len(polygons)};")
    lines.append("")

    lines.append(f"static const MapCircleDef MAP_CIRCLES[MAP_CIRCLE_COUNT] = {{")
    for x, y, r, key in circles:
        color = key_color[key]
        dim = key_dim[key]
        lines.append(f'    {{{x}, {y}, {r}, 0x{color.lstrip("#").upper()}, 0x{dim:06X}, "{key}"}},')
    lines.append("};")
    lines.append("")

    lines.append(f"static const MapLineDef MAP_LINES[MAP_LINE_COUNT] = {{")
    for x1, y1, x2, y2, color in background_lines:
        lines.append(f'    {{{x1}, {y1}, {x2}, {y2}, 0x{color.lstrip("#").upper()}}},')
    lines.append("};")
    lines.append("")

    lines.append(f"static const MapPoint MAP_POLY_POINTS[MAP_POLY_POINT_COUNT] = {{")
    for x, y in poly_points:
        lines.append(f"    {{{x}, {y}}},")
    lines.append("};")
    lines.append("")

    lines.append(f"static const MapPolygonDef MAP_POLYGONS[MAP_POLYGON_COUNT] = {{")
    for offset, count, key in polygons:
        color = key_color[key]
        dim = key_dim[key]
        lines.append(f'    {{{offset}, {count}, 0x{color.lstrip("#").upper()}, 0x{dim:06X}, "{key}"}},')
    lines.append("};")
    lines.append("")

    OUTPUT_PATH.write_text("\n".join(lines), encoding="utf-8")


if __name__ == "__main__":
    sys.exit(main())
