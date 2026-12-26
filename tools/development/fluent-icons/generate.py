"""Compile the pinned monochrome Fluent System Icons subset. No network or pip."""
import argparse
import base64
import hashlib
import json
import math
from pathlib import Path
import re
import tarfile
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parent
PACKAGE = "@fluentui/svg-icons 1.1.348"
SHA512 = "NbIPFqGAf8FhYumpsuuUw5/vEaFmZZ9mY9WcWw5/c/uOlzpHYObDhoHVibHBZ2ciF2fGOpnU5Sgp2soRLL5kTQ=="
NAMES = {
    "Add": "add", "Back": "arrow_left", "Bug": "bug", "Calendar": "calendar",
    "Chart": "data_bar_vertical", "Check": "checkmark", "CheckBox": "checkbox_checked", "ChevronDown": "chevron_down",
    "ChevronLeft": "chevron_left", "ChevronRight": "chevron_right", "ChevronUp": "chevron_up", "Clear": "broom",
    "Clipboard": "clipboard", "Clock": "clock", "Close": "dismiss", "Code": "code",
    "Copy": "copy", "Cut": "cut", "Database": "database", "Delete": "delete",
    "Dismiss": "dismiss", "Document": "document", "Down": "arrow_down", "Download": "arrow_download",
    "Edit": "edit", "EnterFullScreen": "full_screen_maximize", "Error": "error_circle", "ExitFullScreen": "full_screen_minimize",
    "Export": "arrow_export", "Filter": "filter", "Folder": "folder", "FolderAdd": "folder_add",
    "Forward": "arrow_right", "Globe": "globe", "Grid": "grid", "Help": "question_circle",
    "Hidden": "eye_off", "History": "history", "Home": "home", "Image": "image",
    "Import": "arrow_import", "Info": "info", "Link": "link", "List": "list",
    "Lock": "lock_closed", "Mail": "mail", "Maximize": "maximize", "Menu": "navigation",
    "Minimize": "subtract", "More": "more_horizontal", "MoreVertical": "more_vertical", "New": "document_add",
    "Next": "next", "Notification": "alert", "Open": "folder_open", "OpenExternal": "open",
    "PanelLeft": "panel_left", "PanelRight": "panel_right", "Paste": "clipboard_paste", "Pause": "pause",
    "People": "people", "Person": "person", "Pin": "pin", "Play": "play",
    "Power": "power", "Previous": "previous", "Print": "print", "Redo": "arrow_redo",
    "Refresh": "arrow_clockwise", "Restart": "arrow_counterclockwise", "Restore": "square_multiple", "Save": "save",
    "SaveAs": "save_copy", "Search": "search", "SelectAll": "select_all_on", "Send": "send",
    "Settings": "settings", "Share": "share", "Shield": "shield", "Sort": "arrow_sort",
    "SortAscending": "arrow_sort_up", "SortDescending": "arrow_sort_down", "Star": "star", "StarOff": "star_off",
    "Stop": "stop", "Success": "checkmark_circle", "Sync": "arrow_sync", "Table": "table",
    "TextBold": "text_bold", "TextItalic": "text_italic", "TextUnderline": "text_underline", "Tools": "toolbox",
    "Undo": "arrow_undo", "Unlock": "lock_open", "Unpin": "pin_off", "Up": "arrow_up",
    "Upload": "arrow_upload", "Visible": "eye", "Warning": "warning", "ZoomIn": "zoom_in",
    "ZoomOut": "zoom_out",
}
# The package only has 20px variants of these glyphs in the requested sizes.
NORMAL_ONLY = {"save_copy", "power"}
SIZES = (16, 20)


def read_package(path):
    if hashlib.sha512(path.read_bytes()).digest() != base64.b64decode(SHA512):
        raise ValueError(f"Expected the published SHA-512 for {PACKAGE}")
    paths = {}
    namespace = "{http://www.w3.org/2000/svg}"
    with tarfile.open(path, "r:gz") as package:
        for icon in sorted(set(NAMES.values())):
            for side in SIZES:
                if side == 16 and icon in NORMAL_ONLY:
                    continue
                name = f"{icon}_{side}_regular.svg"
                svg = ET.fromstring(package.extractfile("package/icons/" + name).read())
                if (svg.tag != namespace + "svg" or len(svg) != 1 or
                        svg.attrib != {"width": str(side), "height": str(side), "viewBox": f"0 0 {side} {side}"} or
                        svg[0].tag != namespace + "path" or len(svg[0]) or set(svg[0].attrib) != {"d"}):
                    raise ValueError(f"Expected one unstyled, untransformed path in {name}")
                paths[name] = svg[0].attrib["d"]
    return json.dumps(paths, indent=2) + "\n"


def circular_arc(start, end, rx, ry, rotation, large, sweep):
    if not (rx == ry > 0 and rotation == 0 and large in (0, 1) and sweep in (0, 1) and start != end):
        raise ValueError("Generator supports only nondegenerate, axis-aligned circular arcs")
    # SVG endpoint-to-center conversion. Rounded input may need a larger radius.
    half = (end - start) / 2
    radius = max(rx, abs(half))
    height = math.sqrt(max(0, radius**2 - abs(half)**2))
    center = start + half + (1j if large != sweep else -1j) * half / abs(half) * height
    delta = 2 * math.asin(abs(half) / radius)
    if large:
        delta = math.tau - delta
    if not sweep:
        delta = -delta
    # Sagitta under .01 logical pixels (under .08 px at the maximum 768 DPI).
    steps = math.ceil(abs(delta) / (2 * math.acos(1 - .01 / radius)))
    for i in range(1, steps):
        angle = delta * i / steps
        yield center + (start - center) * complex(math.cos(angle), math.sin(angle))
    yield end


def contours(data):
    tokens = re.findall(r"[a-zA-Z]|-?(?:[0-9]*\.)?[0-9]+", data)
    if "".join(tokens) != data.replace(" ", ""):
        raise ValueError("Unexpected path token")
    pos = 0j
    parts = []
    op = ""
    previous = ""
    cursor = 0
    while cursor < len(tokens):
        if tokens[cursor].isalpha():
            op = tokens[cursor]
            cursor += 1
        code = op.upper()
        if code == "Z":
            pos = parts[-1][0]
            op = previous = ""
            continue
        count = {"M": 2, "L": 2, "V": 1, "H": 1, "Q": 4, "T": 2, "C": 6, "S": 4, "A": 7}[code]
        args = list(map(float, tokens[cursor:cursor+count]))
        cursor += count
        origin = pos if op.islower() else 0j
        if code == "V":
            end = complex(pos.real, origin.imag + args[0])
        elif code == "H":
            end = complex(origin.real + args[0], pos.imag)
        else:
            end = origin + complex(*args[-2:])
        if code == "M":
            parts.append([end])
            op = "l" if op.islower() else "L"
        elif code == "A":
            parts[-1].extend(circular_arc(pos, end, *args[:5]))
        elif code in ("Q", "C", "T", "S"):
            # SVG shorthand reflects the previous control point only when
            # both curves are of the same degree, including repeated opcodes.
            if code in ("S", "T"):
                code = "C" if code == "S" else "Q"
                a = 2 * pos - control if previous == code else pos
            else:
                a = origin + complex(*args[:2])
            b = origin + complex(*args[-4:-2]) if code == "C" else a
            control = b
            for i in range(1, 9):
                t, u = i / 8, 1 - i / 8
                point = (u*u*pos + 2*u*t*a + t*t*end if code == "Q" else
                         u**3*pos + 3*u*u*t*a + 3*u*t*t*b + t**3*end)
                parts[-1].append(point)
        else:
            parts[-1].append(end)
        previous = code
        pos = end
    return parts


def compile_paths(paths):
    lines = [f"// Generated by generate.py from {PACKAGE}.",
             "// Copyright (c) 2020 Microsoft Corporation. MIT, see LICENSE."]
    for icon in sorted(set(NAMES.values())):
        for side in SIZES:
            source = 20 if icon in NORMAL_ONLY else side
            key = f"{icon}_{source}_regular.svg"
            data = paths[key] if source != side else paths.pop(key)
            lines.append(f"constexpr Point glyph_{icon}_{side}[] = {{")
            for contour in contours(data):
                points = []
                # Close every filled contour. Negative X separates contours.
                for point in contour + [contour[0]]:
                    point *= side / source
                    x, y = round(point.real * 1024), round(point.imag * 1024)
                    if not (0 <= x <= side * 1024 and 0 <= y <= side * 1024):
                        raise ValueError(f"Point outside viewBox in {key}")
                    if not points or points[-1] != (x, y):
                        points.append((x, y))
                points.append((-1, -1))
                for i in range(0, len(points), 8):
                    lines.append("    " + "".join(f"{{{x},{y}}}," for x, y in points[i:i+8]))
            lines.append("};")
    if paths:
        raise ValueError(f"Unknown variants: {list(paths)}")
    lines.append("constexpr std::string_view identifiers[] = {")
    lines.extend(f'    "{name}",' for name in sorted(NAMES))
    lines.append("};")
    lines.append("constexpr Icon icons[] = {")
    lines.extend(f'    {{glyph_{icon}_16, glyph_{icon}_20}},' for _, icon in sorted(NAMES.items()))
    lines.append("};")
    return "\n".join(lines) + "\n"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", type=Path, help="Import or verify the official local .tgz")
    parser.add_argument("--check", action="store_true", help="Fail on drift without writing files")
    args = parser.parse_args()
    source = ROOT / "paths.json"
    paths = read_package(args.archive) if args.archive else source.read_text(encoding="ascii")
    output = compile_paths(json.loads(paths))
    catalog = "".join(f"{name}\t{icon}\n" for name, icon in sorted(NAMES.items()))
    for path, data in ((source, paths), (ROOT / "icons.inc", output), (ROOT / "names.txt", catalog)):
        if args.check:
            if data != path.read_text(encoding="ascii"):
                raise SystemExit(f"Out of date: {path}")
        elif path != source or args.archive:
            path.write_bytes(data.encode("ascii"))
