"""Create and reuse a Seed 47 review plan and export its interpretation package."""

from collections import defaultdict
from decimal import Decimal, ROUND_CEILING
import hashlib
from io import BytesIO
import math
from pathlib import Path
import random
from xml.etree import ElementTree as ET
from zipfile import ZIP_DEFLATED, ZipFile


GROUPS = {"low": "低风险", "medium": "中风险", "high": "高风险"}
POINT_COLUMNS = (
    "job_id", "point_id", "rank", "longitude", "latitude", "row", "col",
    "product_code", "layer", "risk_group", "risk", "review_group", "required",
    "reference_code", "image_date", "notes",
)
PACKAGE_NAME = "sample_package.zip"
PLAN_VERSION = 1


def _ratio(value):
    return type(value) in (int, float) and 0 <= value <= 1


def _parameters(value):
    low, high = value.get("t_low"), value.get("t_review")
    mode = value.get("review_mode")
    if not (_ratio(low) and _ratio(high) and low < high and mode in ("random", "full")):
        raise ValueError("invalid risk thresholds or review mode")
    parameters = {"t_low": low, "t_review": high, "review_mode": mode}
    if mode == "random":
        ratios = value.get("review_ratios")
        if not isinstance(ratios, dict) or not all(_ratio(ratios.get(group)) for group in ("low", "medium")):
            raise ValueError("invalid low or medium review ratio")
        parameters["review_ratios"] = {group: ratios[group] for group in ("low", "medium")}
    return parameters


def _group(risk, parameters):
    if risk <= parameters["t_low"]:
        return "low"
    if risk <= parameters["t_review"]:
        return "medium"
    return "high"


def _required_count(group, size, parameters):
    if group == "high" or parameters["review_mode"] == "full":
        return size
    ratio = Decimal(str(parameters["review_ratios"][group]))
    return max(1, int((ratio * size).to_integral_value(rounding=ROUND_CEILING)))


def _group_points(result, parameters):
    grid = result["grid"]
    width, height = grid["width"], grid["height"]
    points = result["points"]
    if not 0 < len(points) <= 800 or result["budget"] != len(points):
        raise ValueError("invalid review sample budget")

    cells = defaultdict(list)
    point_groups = {}
    included_layers = defaultdict(int)
    pixels = set()
    for rank, point in enumerate(points, 1):
        point_id, row, col = point["point_id"], point["row"], point["col"]
        layer, risk = point["layer"], point["risk"]
        if (not isinstance(point_id, str) or not point_id.strip() or point_id in point_groups
                or point["rank"] != rank or type(layer) is not int or layer < 0 or not _ratio(risk)
                or type(row) is not int or type(col) is not int or not (0 <= row < height and 0 <= col < width)
                or (row, col) in pixels):
            raise ValueError(f"invalid review point at rank {rank}")
        group = _group(risk, parameters)
        point_groups[point_id] = group
        cells[layer, group].append(point_id)
        included_layers[layer] += 1
        pixels.add((row, col))

    for layer in result["layers"]:
        sample_count = included_layers.pop(layer["layer"], 0)
        if sample_count <= 0 or sample_count != layer["n_h"] or sample_count > layer["N_h"]:
            raise ValueError("original sampling layer counts do not match review points")
    if included_layers:
        raise ValueError("review points reference a missing sampling layer")
    return cells, point_groups


def _wgs84_centers(grid, points):
    from pyproj import Transformer

    a, b, c, d, e, f = grid["transform"]
    if not all(math.isfinite(value) for value in (a, b, c, d, e, f)) or a * e == b * d:
        raise ValueError("invalid evaluation grid transform")
    rows = [point["row"] + 0.5 for point in points]
    cols = [point["col"] + 0.5 for point in points]
    xs = [a * col + b * row + c for row, col in zip(rows, cols)]
    ys = [d * col + e * row + f for row, col in zip(rows, cols)]
    transformer = Transformer.from_crs(grid["crs"], "EPSG:4326", always_xy=True)
    longitudes, latitudes = transformer.transform(xs, ys, errcheck=True)
    return list(zip(longitudes, latitudes))


def make_plan(result, parameters, saved_plan=None):
    """Keep the saved draw for the same published result and review settings."""
    parameters = _parameters(parameters)
    cells, groups = _group_points(result, parameters)
    sample_run_id = result["run_id"]
    seed_input = f"{result['job_id']}/{sample_run_id}/{result['seed']}".encode("utf-8")
    audit_seed = hashlib.sha256(seed_input).hexdigest()
    same_plan = (saved_plan and saved_plan.get("sample_run_id") == sample_run_id
                 and saved_plan.get("parameters") == parameters)
    saved_cells = {(item["layer"], item["review_group"]): item for item in saved_plan["cells"]} if same_plan else {}
    rng = random.Random(audit_seed)

    required = set()
    cell_records = []
    for layer, group in sorted(cells, key=lambda unit: (unit[0], tuple(GROUPS).index(unit[1]))):
        candidates = cells[layer, group]
        size = len(candidates)
        count = _required_count(group, size, parameters)
        if same_plan:
            saved = set(saved_cells[layer, group]["required_point_ids"])
            if len(saved) != count or not saved.issubset(candidates):
                raise ValueError("saved review list does not match its layer and review group")
        else:
            saved = set(rng.sample(candidates, count)) if count < size else set(candidates)
        required.update(saved)
        cell_records.append({
            "layer": layer, "review_group": group, "m": size, "k": count,
            "required_point_ids": [point_id for point_id in candidates if point_id in saved],
        })

    points = result["points"]
    if same_plan:
        coordinates = [(point["longitude"], point["latitude"]) for point in saved_plan["points"]]
    else:
        coordinates = _wgs84_centers(result["grid"], points)
    if len(coordinates) != len(points) or any(
        not (-180 <= lon <= 180 and -90 <= lat <= 90) for lon, lat in coordinates
    ):
        raise ValueError("invalid WGS84 review coordinates")
    plan = {
        "version": PLAN_VERSION, "sample_run_id": sample_run_id,
        "parameters": parameters, "audit_seed": audit_seed, "cells": cell_records,
        "points": [
            {"point_id": point_id, "longitude": lon, "latitude": lat,
             "review_group": groups[point_id], "required": point_id in required}
            for point_id, (lon, lat) in zip(groups, coordinates)
        ],
    }
    if same_plan and plan != saved_plan:
        raise ValueError("saved review plan does not match the published sampling result")
    return plan


def _xml(root):
    return ET.tostring(root, encoding="utf-8", xml_declaration=True)


def _kml(group, points):
    root = ET.Element("kml", xmlns="http://www.opengis.net/kml/2.2")
    doc = ET.SubElement(root, "Document")
    ET.SubElement(doc, "name").text = GROUPS[group]
    for point in points:
        mark = ET.SubElement(doc, "Placemark")
        ET.SubElement(mark, "name").text = point["point_id"]
        metadata = ET.SubElement(mark, "ExtendedData")
        for key in ("product_code", "risk", "layer", "risk_group", "review_group", "required"):
            entry = ET.SubElement(metadata, "Data", name=key)
            value = point[key]
            ET.SubElement(entry, "value").text = str(value).lower() if type(value) is bool else str(value)
        position = ET.SubElement(mark, "Point")
        ET.SubElement(position, "coordinates").text = f"{point['longitude']},{point['latitude']},0"
    return _xml(root)


_SHEET_NS = "http://schemas.openxmlformats.org/spreadsheetml/2006/main"
_PKG_NS = "http://schemas.openxmlformats.org/package/2006/relationships"
_RELS_NS = "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
_CONTENT_NS = "http://schemas.openxmlformats.org/package/2006/content-types"
_SHEET_MIME = "application/vnd.openxmlformats-officedocument.spreadsheetml."


def _sheet(rows, widths, filter_header):
    root = ET.Element("worksheet", xmlns=_SHEET_NS)
    if filter_header:
        views = ET.SubElement(root, "sheetViews")
        view = ET.SubElement(views, "sheetView", workbookViewId="0")
        ET.SubElement(view, "pane", ySplit="1", topLeftCell="A2", activePane="bottomLeft", state="frozen")
    columns = ET.SubElement(root, "cols")
    for index, width in enumerate(widths, 1):
        ET.SubElement(columns, "col", min=str(index), max=str(index), width=str(width), customWidth="1")
    sheet_data = ET.SubElement(root, "sheetData")
    for number, row in enumerate(rows, 1):
        element = ET.SubElement(sheet_data, "row", r=str(number))
        for index, value in enumerate(row):
            if value is None:
                continue
            # All supplied tables have at most 16 columns (A to P).
            address = f"{chr(ord('A') + index)}{number}"
            cell = ET.SubElement(element, "c", r=address)
            if type(value) is bool:
                cell.set("t", "b")
                ET.SubElement(cell, "v").text = str(int(value))
            elif type(value) is float or (type(value) is int and abs(value) < 10**15):
                ET.SubElement(cell, "v").text = str(value)
            else:
                # Inline strings keep IDs, long integer codes and user text verbatim.
                cell.set("t", "inlineStr")
                text = ET.SubElement(ET.SubElement(cell, "is"), "t", {"xml:space": "preserve"})
                text.text = str(value)
    if filter_header:
        ET.SubElement(root, "autoFilter", ref=f"A1:P{len(rows)}")
    return _xml(root)


def _workbook(sheets):
    output = BytesIO()
    with ZipFile(output, "w", compression=ZIP_DEFLATED) as archive:
        types = ET.Element("Types", xmlns=_CONTENT_NS)
        ET.SubElement(types, "Default", Extension="rels",
                      ContentType="application/vnd.openxmlformats-package.relationships+xml")
        ET.SubElement(types, "Default", Extension="xml", ContentType="application/xml")
        ET.SubElement(types, "Override", PartName="/xl/workbook.xml", ContentType=_SHEET_MIME + "sheet.main+xml")
        root_rels = ET.Element("Relationships", xmlns=_PKG_NS)
        ET.SubElement(root_rels, "Relationship", Id="rId1", Type=_RELS_NS + "/officeDocument",
                      Target="xl/workbook.xml")
        workbook = ET.Element("workbook", {"xmlns": _SHEET_NS, "xmlns:r": _RELS_NS})
        views = ET.SubElement(workbook, "bookViews")
        ET.SubElement(views, "workbookView")
        names = ET.SubElement(workbook, "sheets")
        workbook_rels = ET.Element("Relationships", xmlns=_PKG_NS)
        for index, (name, rows, widths, filter_header) in enumerate(sheets, 1):
            path = f"worksheets/sheet{index}.xml"
            reference = f"rId{index}"
            ET.SubElement(names, "sheet", name=name, sheetId=str(index), attrib={"r:id": reference})
            ET.SubElement(workbook_rels, "Relationship", Id=reference, Type=_RELS_NS + "/worksheet", Target=path)
            ET.SubElement(types, "Override", PartName="/xl/" + path, ContentType=_SHEET_MIME + "worksheet+xml")
            archive.writestr("xl/" + path, _sheet(rows, widths, filter_header))
        archive.writestr("[Content_Types].xml", _xml(types))
        archive.writestr("_rels/.rels", _xml(root_rels))
        archive.writestr("xl/workbook.xml", _xml(workbook))
        archive.writestr("xl/_rels/workbook.xml.rels", _xml(workbook_rels))
    return output.getvalue()


def _instructions(result, year, legend, plan):
    settings = plan["parameters"]
    rows = [
        ("Seed 47 解译表说明", None),
        ("job_id（任务 ID）", result["job_id"]),
        ("抽样运行 ID", result["run_id"]),
        ("产品年份", year),
        ("低风险上限", settings["t_low"]),
        ("中风险上限", settings["t_review"]),
        ("核验方式", "全量核验" if settings["review_mode"] == "full" else "随机核验"),
        ("核验种子", plan["audit_seed"]),
    ]
    if settings["review_mode"] == "random":
        rows.extend([
            ("低风险核验比例", settings["review_ratios"]["low"]),
            ("中风险核验比例", settings["review_ratios"]["medium"]),
        ])
    rows.extend([
        ("分组规则", "低风险包含低风险上限。中风险包含中风险上限。超过中风险上限为高风险。"),
        ("核验规则", "全量模式和高风险组逐点核验。随机模式下，中低风险按原抽样层和解译组抽查，每个非空单元至少核验一点。"),
        ("required", "TRUE 表示必填。FALSE 点可补填。"),
        ("reference_code", "填写下方图例中的整数参考地类编码。编码 0 有独立含义。未解译的可选点留空。"),
        ("image_date、notes", "可填写影像日期、判读依据及备注。"),
        ("任务与点号", "保留 job_id 和 point_id。可调整组内行顺序。"),
        ("坐标", "WGS84，经度在前，纬度在后。row 和 col 从 0 开始。"),
        ("地类编码", "类别名称"),
    ])
    rows.extend((entry["code"], entry["name"]) for entry in legend)
    return rows


def write_package(path: Path, result, year, legend, plan):
    grouped = {group: [] for group in GROUPS}
    for sample, review in zip(result["points"], plan["points"]):
        point = {**sample, **review, "job_id": result["job_id"]}
        grouped[point["review_group"]].append(point)

    widths = (42, 47, 9, 20, 20, 9, 9, 17, 10, 15, 17, 16, 13, 18, 16, 34)
    sheets = []
    with ZipFile(path, "w", compression=ZIP_DEFLATED) as archive:
        for group, label in GROUPS.items():
            points = grouped[group]
            archive.writestr(f"{group}.kml", _kml(group, points))
            rows = [POINT_COLUMNS, *(tuple(point.get(key) for key in POINT_COLUMNS) for point in points)]
            sheets.append((label, rows, widths, True))
        sheets.append(("说明", _instructions(result, year, legend, plan), (28, 115), False))
        archive.writestr("interpretation.xlsx", _workbook(sheets))
