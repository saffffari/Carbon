#!/usr/bin/env python3
"""Carbon mesh-backed orthographic SVG/PDF export. No geometry is modified.

Requires Python 3, NumPy, Pycairo and the installed Neue Haas Grotesk fonts.
Visibility clips projected edge intervals analytically against opaque triangles;
it does not sample rays or draw the tessellation wireframe.
"""
import argparse
import base64
import datetime
import html
import json
import math
import os
from pathlib import Path
import subprocess
import textwrap

import cairo
import numpy as np

PAGE = (1224.0, 792.0)  # 17 x 11 inches, points
WEIGHTS = (0.18, 0.35, 0.55, 0.80, 1.00)
FONT_DIR = Path.home() / ".local/share/fonts/NHaasGrotesk"
FONTS = {"medium": ("NHaasGroteskDSPro-65Md.otf", "NeueHaasGroteskDisp Pro Md"),
         "thin": ("NHaasGroteskDSPro-25Th.otf", "NeueHaasGroteskDisp Pro Thin"),
         "light": ("NHaasGroteskDSPro-35XLt.otf", "NeueHaasGroteskDisp Pro XLt")}


def verify_fonts():
    for filename, family in FONTS.values():
        path = FONT_DIR / filename
        if not path.is_file():
            raise ValueError(f"Required font is missing: {path}")
        match = subprocess.check_output(["fc-match", "-f", "%{family}", family], text=True)
        if "Neue" not in match or "Haas" not in match:
            raise ValueError(f"Fontconfig did not resolve the required font: {family}")


def cross2(a, b):
    return a[..., 0] * b[..., 1] - a[..., 1] * b[..., 0]


class TriangleIndex:
    """Bounding-box hierarchy in projection space, independent of mesh density."""
    def __init__(self, triangles):
        self.low = triangles[:, :, :2].min(axis=1)
        self.high = triangles[:, :, :2].max(axis=1)
        self.nodes = []
        self.root = self.build(np.arange(len(triangles), dtype=np.int64))

    def build(self, ids):
        lo, hi = self.low[ids].min(axis=0), self.high[ids].max(axis=0)
        node = len(self.nodes)
        self.nodes.append(None)
        if len(ids) <= 32:
            self.nodes[node] = (lo, hi, ids, -1, -1)
        else:
            axis = int(np.argmax(hi - lo))
            centers = self.low[ids, axis] + self.high[ids, axis]
            order = np.argpartition(centers, len(ids) // 2)
            ordered = ids[order]
            mid = len(ids) // 2
            left, right = self.build(ordered[:mid]), self.build(ordered[mid:])
            self.nodes[node] = (lo, hi, None, left, right)
        return node

    def query(self, a, b, eps):
        lo, hi = np.minimum(a, b) - eps, np.maximum(a, b) + eps
        stack, chunks = [self.root], []
        while stack:
            nlo, nhi, ids, left, right = self.nodes[stack.pop()]
            if np.any(nlo > hi) or np.any(nhi < lo):
                continue
            if ids is not None:
                mask = np.all(self.low[ids] <= hi, axis=1) & np.all(self.high[ids] >= lo, axis=1)
                chunks.append(ids[mask])
            else:
                stack.extend((left, right))
        return np.concatenate(chunks) if chunks else np.empty(0, dtype=np.int64)


def visible_intervals(a, b, triangles, eps):
    """Subtract intervals inside projected triangles and behind their planes."""
    if not len(triangles):
        return [(0., 1.)]
    t = triangles
    area = cross2(t[:, 1, :2] - t[:, 0, :2], t[:, 2, :2] - t[:, 0, :2])
    valid = np.abs(area) > eps * eps
    t, area = t[valid], area[valid]
    if not len(t):
        return [(0., 1.)]
    low, high = np.zeros(len(t)), np.ones(len(t))
    sign = np.sign(area)
    for side in range(3):
        start, end = t[:, side, :2], t[:, (side + 1) % 3, :2]
        direction = end - start
        value = cross2(direction, a[:2] - start) * sign
        slope = cross2(direction, (b - a)[:2]) * sign
        parallel = np.abs(slope) < eps * eps
        high[parallel & (value < -eps * eps)] = -1
        positive, negative = slope > eps * eps, slope < -eps * eps
        low[positive] = np.maximum(low[positive], -value[positive] / slope[positive])
        high[negative] = np.minimum(high[negative], -value[negative] / slope[negative])
    normal = np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])
    dx, dy = -normal[:, 0] / normal[:, 2], -normal[:, 1] / normal[:, 2]
    z0 = t[:, 0, 2] + dx * (a[0] - t[:, 0, 0]) + dy * (a[1] - t[:, 0, 1])
    value = z0 - a[2] - eps
    slope = dx * (b[0] - a[0]) + dy * (b[1] - a[1]) - (b[2] - a[2])
    parallel = np.abs(slope) < eps
    high[parallel & (value <= 0)] = -1
    positive, negative = slope > eps, slope < -eps
    low[positive] = np.maximum(low[positive], -value[positive] / slope[positive])
    high[negative] = np.minimum(high[negative], -value[negative] / slope[negative])
    intervals = sorted((max(0., x), min(1., y)) for x, y in zip(low, high)
                       if y > x + 1e-12 and y > 0 and x < 1)
    visible, start = [], 0.
    for lo, hi in intervals:
        if lo > start + 1e-10:
            visible.append((start, lo))
        start = max(start, hi)
    if start < 1 - 1e-10:
        visible.append((start, 1.))
    return visible


def project_visible(vertices, tris, edges, basis):
    p = vertices @ np.asarray(basis, dtype=float).T
    triangles = p[tris]
    normal = np.cross(triangles[:, 1] - triangles[:, 0], triangles[:, 2] - triangles[:, 0])
    index = TriangleIndex(triangles)
    extent = max(float(np.ptp(p, axis=0).max()), 1e-6)
    eps = max(extent * 1e-8, 1e-8)
    minimum = p[:, 2].min()
    depth_range = max(float(np.ptp(p[:, 2])), eps)
    unique, segments = set(), []
    for v0, v1, t0, t1, feature in edges:
        if not feature and t0 >= 0 and t1 >= 0 and normal[t0, 2] * normal[t1, 2] >= 0:
            continue
        a, b = p[v0], p[v1]
        if np.linalg.norm(b[:2] - a[:2]) < eps:
            continue
        candidates = index.query(a[:2], b[:2], eps)
        candidates = candidates[(candidates != t0) & (candidates != t1)]
        for lo, hi in visible_intervals(a, b, triangles[candidates], eps):
            start, finish = a + (b - a) * lo, a + (b - a) * hi
            if np.linalg.norm(finish[:2] - start[:2]) < eps:
                continue
            key = tuple(sorted((tuple(np.rint(start[:2] / eps).astype(np.int64)),
                                tuple(np.rint(finish[:2] / eps).astype(np.int64)))))
            if key in unique:
                continue
            unique.add(key)
            weight = WEIGHTS[min(4, int(((start[2] + finish[2]) / 2 - minimum) / depth_range * 5))]
            segments.append((start[:2], finish[:2], weight))
    return join_segments(segments, eps), p.min(axis=0), p.max(axis=0)


def join_segments(segments, eps):
    """Join same-weight degree-two chains without altering model coordinates."""
    by_weight = {}
    for a, b, weight in segments:
        by_weight.setdefault(weight, []).append((a, b))
    paths = []
    for weight, lines in sorted(by_weight.items()):
        nodes, positions = {}, {}
        links = []
        for i, (a, b) in enumerate(lines):
            keys = tuple(tuple(np.rint(point / eps).astype(np.int64)) for point in (a, b))
            links.append(keys)
            for key, point in zip(keys, (a, b)):
                nodes.setdefault(key, []).append(i)
                positions[key] = point
        used = set()
        starts = [key for key in nodes if len(nodes[key]) != 2] + list(nodes)
        for key in starts:
            for first in nodes[key]:
                if first in used:
                    continue
                points, current, edge = [positions[key]], key, first
                while edge not in used:
                    used.add(edge)
                    end = links[edge][1] if links[edge][0] == current else links[edge][0]
                    points.append(positions[end])
                    available = [i for i in nodes[end] if i not in used]
                    if len(nodes[end]) != 2 or not available:
                        break
                    current, edge = end, available[0]
                paths.append((np.asarray(points), weight))
    return paths


class Sheet:
    def __init__(self, width=PAGE[0], height=PAGE[1], physical_width=None):
        self.width, self.height, self.items = width, height, []
        self.physical_width = physical_width or width
        self.stroke_scale = width / self.physical_width

    def line(self, points, width=.1):
        self.items.append(("line", np.asarray(points, dtype=float).tolist(), width))

    def text(self, x, y, text, size=11, face="light"):
        self.items.append(("text", float(x), float(y), str(text), size, face))

    def image(self, x, y, width, height, path):
        self.items.append(("image", x, y, width, height, str(path)))

    def svg(self, path):
        parts = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{self.physical_width}pt" height="{self.height/self.stroke_scale}pt" viewBox="0 0 {self.width} {self.height}">',
                 '<rect width="100%" height="100%" fill="#ffffff"/>']
        for item in self.items:
            if item[0] == "line":
                commands = "M " + " L ".join(f"{x:.6f},{y:.6f}" for x, y in item[1])
                # Round down so serialization can never make 1.00 pt exceed
                # the maximum after viewBox-to-physical-page conversion.
                stroke = math.floor(item[2] * self.stroke_scale * 1e9) / 1e9
                parts.append(f'<path d="{commands}" stroke="#000000" stroke-width="{stroke:.9f}" stroke-linecap="round" stroke-linejoin="round" fill="none"/>')
            elif item[0] == "text":
                _, x, y, text, size, face = item
                family = FONTS[face][1]
                parts.append(f'<text x="{x}" y="{y}" font-family="{family}" font-size="{size}" fill="#000000">{html.escape(text)}</text>')
            elif item[0] == "image":
                _, x, y, w, h, source = item
                data = base64.b64encode(Path(source).read_bytes()).decode()
                parts.append(f'<image x="{x}" y="{y}" width="{w}" height="{h}" href="data:image/png;base64,{data}"/>')
        parts.append('</svg>')
        path.write_text("\n".join(parts), encoding="utf-8")

    def paint(self, ctx):
        ctx.set_source_rgb(1, 1, 1)
        ctx.paint()
        ctx.set_source_rgb(0, 0, 0)
        ctx.set_line_cap(cairo.LINE_CAP_ROUND)
        ctx.set_line_join(cairo.LINE_JOIN_ROUND)
        for item in self.items:
            if item[0] == "line":
                ctx.set_line_width(item[2] * self.stroke_scale)
                ctx.move_to(*item[1][0])
                for point in item[1][1:]:
                    ctx.line_to(*point)
                ctx.stroke()
            elif item[0] == "text":
                _, x, y, text, size, face = item
                ctx.select_font_face(FONTS[face][1])
                ctx.set_font_size(size)
                ctx.move_to(x, y)
                ctx.show_text(text)
            elif item[0] == "image":
                _, x, y, w, h, source = item
                surface = cairo.ImageSurface.create_from_png(source)
                ctx.save()
                ctx.translate(x, y)
                ctx.scale(w / surface.get_width(), h / surface.get_height())
                ctx.set_source_surface(surface)
                ctx.paint()
                ctx.restore()


def arrow(sheet, tip, direction, length=4):
    tip, direction = np.asarray(tip), np.asarray(direction, dtype=float)
    direction /= np.linalg.norm(direction)
    side = np.asarray([-direction[1], direction[0]])
    sheet.line([tip + direction * length + side * length * .35, tip,
                tip + direction * length - side * length * .35])


def horizontal_dimension(sheet, x0, x1, anchor_y, dim_y, label):
    sheet.line([[x0, anchor_y], [x0, dim_y + 4]])
    sheet.line([[x1, anchor_y], [x1, dim_y + 4]])
    sheet.line([[x0, dim_y], [x1, dim_y]])
    arrow(sheet, [x0, dim_y], [1, 0]); arrow(sheet, [x1, dim_y], [-1, 0])
    sheet.text((x0 + x1) / 2 - len(label) * 2.6, dim_y + 14, label)


def vertical_dimension(sheet, anchor_x, dim_x, y0, y1, label):
    sheet.line([[anchor_x, y0], [dim_x - 4, y0]])
    sheet.line([[anchor_x, y1], [dim_x - 4, y1]])
    sheet.line([[dim_x, y0], [dim_x, y1]])
    arrow(sheet, [dim_x, y0], [0, 1]); arrow(sheet, [dim_x, y1], [0, -1])
    sheet.text(dim_x - len(label) * 5.5 - 7, (y0 + y1) / 2, label)


def title_footer(sheet, config, subtitle, page, scale=""):
    title = config.get("title", "")
    if title:
        sheet.text(24, 55, title, 40, "medium")
        sheet.text(24, 101, subtitle, 40, "thin")
    else:
        sheet.text(24, 64, subtitle, 40, "thin")
    client, studio = config.get("client", ""), config.get("studio", "")
    x = 24
    if client:
        sheet.text(x, sheet.height - 24, client, 12, "thin")
        x += len(client) * 6.5 + 20
    stamp = config.get("stamp", "")
    if stamp:
        sheet.image(x, sheet.height - 61, 42, 42, stamp)
        x += 50
    if studio:
        sheet.text(x, sheet.height - 24, studio, 12, "medium")
    revision = config.get("revision", "")
    metadata = f'{page} / 11 x 17 in / mm / {datetime.date.today().isoformat()}'
    if revision: metadata += f' / REV {revision}'
    sheet.text(sheet.width - 340, sheet.height - 24, metadata, 10)
    if scale: sheet.text(sheet.width - 340, sheet.height - 40, scale, 10)


def orthographic_sheet(vertices, tris, edges, config):
    sheet = Sheet()
    dims = np.ptp(vertices, axis=0)
    lo, hi = vertices.min(axis=0), vertices.max(axis=0)
    dx, dy, dz = np.maximum(dims, 1e-9)
    # One shared physical scale; third-angle plan above front, right at right.
    s = min(930 / (dx + dy), 465 / (dy + dz))
    ratios = [base * 10**exponent for exponent in range(-9, 10) for base in (1, 2, 2.5, 5)]
    physical = 72 / 25.4
    fitting = [r for r in ratios if r * physical <= s]
    s = max(fitting) * physical if fitting else s
    scale_ratio = s / physical
    scale_label = f'SCALE 1:{1 / scale_ratio:g}' if scale_ratio <= 1 else f'SCALE {scale_ratio:g}:1'
    title_footer(sheet, config, "Orthographic views", "01", scale_label)
    xleft = 105 + max(0, (930 - s * (dx + dy)) / 2)
    right_x = xleft + dx * s + 85
    front_bottom = 675
    top_bottom = front_bottom - dz * s - 80
    projections = [
        ("FRONT", ((1,0,0),(0,0,1),(0,-1,0)), xleft - lo[0]*s, front_bottom + lo[2]*s),
        ("TOP", ((1,0,0),(0,1,0),(0,0,1)), xleft - lo[0]*s, top_bottom + lo[1]*s),
        ("RIGHT", ((0,1,0),(0,0,1),(1,0,0)), right_x - lo[1]*s, front_bottom + lo[2]*s),
    ]
    # Corresponding physical extents are geometrically connected across views.
    for x in (xleft, xleft + dx*s):
        sheet.line([[x, top_bottom], [x, front_bottom - dz*s]])
    for y in (front_bottom, front_bottom - dz*s):
        sheet.line([[xleft + dx*s, y], [right_x, y]])
    all_paths = {}
    for label, basis, ox, oy in projections:
        print(f'Projecting {label.lower()}...', flush=True)
        paths, pmin, pmax = project_visible(vertices, tris, edges, basis)
        all_paths[label] = paths
        for points, weight in paths:
            mapped = np.column_stack((points[:,0] * s + ox, -points[:,1] * s + oy))
            sheet.line(mapped, weight)
        sheet.text(ox+pmin[0]*s, oy-pmax[1]*s-15, label, 12, "medium")
    horizontal_dimension(sheet, xleft, xleft + dx*s, front_bottom, front_bottom+28, f'{dx:.3f} mm')
    vertical_dimension(sheet, xleft, xleft-25, front_bottom-dz*s, front_bottom, f'{dz:.3f} mm')
    horizontal_dimension(sheet, right_x, right_x+dy*s, front_bottom, front_bottom+28, f'{dy:.3f} mm')
    sheet.text(24, 135 if config.get("title") else 100,
               'MESH-BASED REVIEW / overall extents only / third-angle projection / hidden geometry omitted', 11)
    return sheet, all_paths, scale_label


def notes_sheets(config, vertices, tris):
    notes = ["MODEL AND MANUFACTURING REVIEW", "",
             "Source: " + config.get("source", "Unspecified imported geometry"),
             f"Mesh: {len(vertices):,} vertices / {len(tris):,} triangles.",
             "Geometry and dimensions are derived from the committed triangle mesh in millimeters.",
             "Dimensions show overall extents, not nominal tolerances, hole fits or manufacturing acceptance.",
             "Confirm source CAD, units, material, stock, finish, tolerances and fastening requirements before manufacture.",
             "Visibility uses continuous projected edge/triangle clipping; surfaces are treated as opaque.",
             "No hidden-edge layer, invented machining dimensions, fabricated stamp or approval is included.",
             "Cast shadows are omitted in orthographic sheets; this exporter has no verified receiver-shadow pass.",
             "", "PROJECT NOTES", config.get("notes", "No project manufacturing strategy supplied."), "",
             "COMPONENTS / BILL OF MATERIALS", config.get("bom", "No sourced BOM was supplied with this mesh export.")]
    lines = []
    for paragraph in notes:
        for line in paragraph.splitlines() or [""]:
            lines.extend(textwrap.wrap(line, width=118, break_long_words=True) or [""])
    pages = []
    for start in range(0, len(lines), 35):
        page = Sheet()
        title_footer(page, config, "Build notes", f'{len(pages)+2:02d}')
        for i, line in enumerate(lines[start:start+35]):
            page.text(38, 155 + i*15, line, 11)
        pages.append(page)
    return pages


def studio_sheet(vertices, tris, edges, config, view_name="axonometric"):
    # 5120 x 2880 native canvas; stroke physical size remains <= 1 pt.
    sheet = Sheet(5120, 2880, physical_width=1224)
    if view_name == "axonometric":
        right = np.array([-1., 1., 0.]); right /= np.linalg.norm(right)
        view = np.array([1., 1., 1.]); view /= np.linalg.norm(view)
        up = np.cross(view, right)
    else:
        bases = {
            "front": ([1.,0.,0.], [0.,0.,1.], [0.,-1.,0.]),
            "top": ([1.,0.,0.], [0.,1.,0.], [0.,0.,1.]),
            "right": ([0.,1.,0.], [0.,0.,1.], [1.,0.,0.]),
        }
        if view_name not in bases:
            raise ValueError("Unknown technical view")
        right, up, view = map(np.array, bases[view_name])
    paths, low, high = project_visible(vertices, tris, edges, (right, up, view))
    size = np.maximum(high[:2] - low[:2], 1e-9)
    scale = min(4550 / size[0], 2350 / size[1])
    center = (low[:2] + high[:2]) / 2
    for points, weight in paths:
        mapped = (points - center) * scale
        mapped[:,0] += 2560; mapped[:,1] = -mapped[:,1] + 1510
        sheet.line(mapped, weight)
    if config.get("title"): sheet.text(110, 150, config["title"], 96, "medium")
    sheet.text(110, 270 if config.get("title") else 150, "Technical " + view_name, 96, "thin")
    sheet.text(110, 2790, "MESH-BASED REVIEW / 5120 x 2880 / native Studio Display canvas / vector source", 26)
    return sheet


def export(request, output):
    verify_fonts()
    vertices = np.asarray(request["vertices"], dtype=float)
    tris = np.asarray(request["triangles"], dtype=np.int64)
    edges = np.asarray(request["edges"], dtype=np.int64)
    if vertices.ndim != 2 or vertices.shape[1] != 3 or not np.isfinite(vertices).all():
        raise ValueError("Invalid mesh vertices")
    if not len(tris) or tris.ndim != 2 or tris.shape[1] != 3 or tris.min() < 0 or tris.max() >= len(vertices):
        raise ValueError("Invalid mesh triangles")
    if edges.ndim != 2 or edges.shape[1] != 5 or not len(edges):
        raise ValueError("Invalid mesh edges")
    if edges[:, :2].min() < 0 or edges[:, :2].max() >= len(vertices):
        raise ValueError("Invalid edge vertex indices")
    if edges[:, 2:4].min() < -1 or edges[:, 2:4].max() >= len(tris):
        raise ValueError("Invalid edge triangle indices")
    config = request.get("config", {})
    stamp = config.get("stamp")
    if stamp and not Path(stamp).is_file():
        raise ValueError("Authentic stamp path does not exist")
    output = Path(output)
    output.mkdir(parents=True, exist_ok=False)
    (output / "request.json").write_text(json.dumps(request), encoding="utf-8")
    sheet, _, scale = orthographic_sheet(vertices, tris, edges, config)
    pages = [sheet] + notes_sheets(config, vertices, tris)
    pdf = cairo.PDFSurface(str(output / "drawings.pdf"), *PAGE)
    for index, page in enumerate(pages):
        page.svg(output / f'sheet-{index+1:02d}.svg')
        page.paint(cairo.Context(pdf)); pdf.show_page()
    pdf.finish()
    technical_views = []
    for view_name in ("axonometric", "front", "top", "right"):
        print(f'Projecting native 5K {view_name}...', flush=True)
        studio = studio_sheet(vertices, tris, edges, config, view_name)
        stem = "technical-studio-5k" if view_name == "axonometric" else f"technical-{view_name}-5k"
        studio.svg(output / (stem + ".svg"))
        technical_views.append(stem + ".svg")
        if config.get("png", True):
            surface = cairo.ImageSurface(cairo.FORMAT_ARGB32, 5120, 2880)
            studio.paint(cairo.Context(surface))
            surface.write_to_png(str(output / (stem + ".png")))
    (output / "verification.json").write_text(json.dumps({
        "page_size_pt": PAGE, "pages": len(pages), "scale": scale,
        "stroke_weights_pt": [.1, *WEIGHTS], "stroke_color": "#000000",
        "visible_geometry_only": True, "basis": "committed mesh in millimeters",
        "studio_canvas": [5120,2880], "technical_views": technical_views, "source": config.get("source", ""),
        "limitations": ["Mesh-based dimensions", "No fabrication acceptance", "No receiver shadows"]}, indent=2))
    print(f'Exported {len(pages)} SVG/PDF sheets and four native 5K technical views to {output}', flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("request"); parser.add_argument("output")
    args = parser.parse_args()
    try:
        export(json.loads(Path(args.request).read_text()), args.output)
    except Exception as error:
        print(f'Carbon drawing export failed: {error}', flush=True)
        raise SystemExit(1)
