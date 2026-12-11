"""Create and reuse a Seed 47 review plan and export its interpretation package."""

from collections import Counter, defaultdict
from dataclasses import dataclass
from datetime import datetime, time, timedelta
from decimal import Decimal, InvalidOperation, ROUND_CEILING
import hashlib
from io import BytesIO
import math
from pathlib import Path
import posixpath
import random
import re
from xml.etree import ElementTree as ET
from zipfile import ZIP_DEFLATED, BadZipFile, ZipFile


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


@dataclass(frozen=True)
class _Cell:
    kind: str = ""
    text: str = ""
    style: int = 0


_EMPTY_CELL = _Cell()


def _xml_part(archive, path):
    member = archive.getinfo(path)
    if member.file_size > 64 * 1024 * 1024:
        raise ValueError("工作簿内的 XML 文件过大")
    data = archive.read(member)
    if b"<!DOCTYPE" in data.replace(b"\x00", b""):
        raise ValueError("工作簿包含不支持的 XML 文档类型声明")
    return ET.fromstring(data)


def _xlsx_text(element):
    parts = element.findall("{*}t") + element.findall("{*}r/{*}t")
    text = "".join(part.text or "" for part in parts)
    return re.sub(r"_x([0-9A-Fa-f]{4})_", lambda match: chr(int(match[1], 16)), text)


def _xlsx_relationships(archive):
    root = _xml_part(archive, "xl/_rels/workbook.xml.rels")
    relationships = {}
    for element in root.findall("{*}Relationship"):
        if element.get("TargetMode") == "External":
            continue
        target = element.attrib["Target"]
        path = target.lstrip("/") if target.startswith("/") else posixpath.join("xl", target)
        relationships[element.attrib["Id"]] = (element.attrib["Type"].rsplit("/", 1)[-1], posixpath.normpath(path))
    return relationships


def _date_styles(styles):
    custom = {int(item.attrib["numFmtId"]): item.attrib["formatCode"]
              for item in styles.findall("{*}numFmts/{*}numFmt")}
    built_in = {*range(14, 23), *range(27, 37), *range(45, 48), *range(50, 59)}
    result = set()
    for index, style in enumerate(styles.findall("{*}cellXfs/{*}xf")):
        number = int(style.get("numFmtId", "0"))
        # Ignore quoted text, escapes, padding and locale or colour tags.
        code = re.sub(r'"[^"]*"|\\.|_.|\*.|\[[^\]]*\]', "", custom.get(number, ""))
        if number in built_in or re.search(r"[ydhsm]", code, re.IGNORECASE):
            result.add(index)
    return result


def _workbook_parts(archive):
    workbook = _xml_part(archive, "xl/workbook.xml")
    relationships = _xlsx_relationships(archive)
    sheets = {}
    for sheet in workbook.findall("{*}sheets/{*}sheet"):
        identifier = next((value for name, value in sheet.attrib.items() if name.endswith("}id")), "")
        tag, path = relationships.get(identifier, ("", ""))
        if tag == "worksheet":
            name = sheet.attrib["name"]
            if name in sheets:
                raise ValueError(f"工作表名称重复：{name}")
            sheets[name] = path
    strings = []
    dates = set()
    for tag, path in relationships.values():
        if tag == "sharedStrings":
            strings = [_xlsx_text(item) for item in _xml_part(archive, path).findall("{*}si")]
        elif tag == "styles":
            dates = _date_styles(_xml_part(archive, path))
    properties = workbook.find("{*}workbookPr")
    epoch1904 = properties is not None and properties.get("date1904") in ("1", "true")
    return sheets, strings, dates, epoch1904


def _sheet_rows(archive, path):
    root = _xml_part(archive, path)
    for index, row in enumerate(root.findall("{*}sheetData/{*}row"), 1):
        number = int(row.get("r", index))
        cells = {}
        for cell in row.findall("{*}c"):
            column = cell.get("r", "").rstrip("0123456789")
            if column:
                cells[column] = cell
        yield number, cells


def _read_cell(element, strings):
    if element is None:
        return _EMPTY_CELL
    if element.find("{*}f") is not None:
        return _Cell("formula")
    kind = element.get("t", "n")
    if kind == "inlineStr":
        inline = element.find("{*}is")
        return _Cell("str", _xlsx_text(inline)) if inline is not None else _EMPTY_CELL
    text = element.findtext("{*}v")
    if not text:
        return _EMPTY_CELL
    if kind == "s":
        index = int(text)
        if not 0 <= index < len(strings):
            raise ValueError("工作簿包含无效的共享字符串索引")
        return _Cell("str", strings[index])
    return _Cell(kind, text, int(element.get("s", "0")))


def _reference(cell, codes):
    if not cell.kind or (cell.kind == "str" and not cell.text.strip()):
        return None
    value = cell.text.strip()
    if cell.kind not in ("n", "str") or (cell.kind == "str" and not re.fullmatch(r"[+-]?[0-9]+", value)):
        raise ValueError("参考地类须填写图例中的整数编码")
    try:
        number = Decimal(value)
    except InvalidOperation as error:
        raise ValueError("参考地类须填写图例中的整数编码") from error
    if not number.is_finite() or number not in codes:
        raise ValueError(f"参考地类编码不在任务图例中：{value[:80]}")
    return int(number)


def _annotation(cell, field, date_styles, epoch1904):
    if cell.kind in ("formula", "e"):
        raise ValueError(f"{field} 须填写日期或文字，或留空")
    if field != "image_date" or cell.kind != "n" or cell.style not in date_styles:
        return cell.text
    try:
        days = float(cell.text)
        epoch = datetime(1904, 1, 1) if epoch1904 else datetime(1899, 12, 30)
        if not epoch1904 and 0 < days < 60:
            days += 1
        date = epoch + timedelta(milliseconds=round(days * 86_400_000))
    except (ValueError, OverflowError) as error:
        raise ValueError("image_date 无法转换为日期") from error
    return date.date().isoformat() if date.time() == time() else date.isoformat()


def _issue(sheet, row, point_id, code, message):
    return {"sheet": sheet, "row": row, "point_id": point_id, "code": code, "message": message}


def _check_workbook_identity(archive, sheets, strings, result):
    name = "说明"
    if name not in sheets:
        return [_issue(name, 1, "", "missing_sheet", "找不到原解译工作簿的说明表")]
    expected = {"job_id（任务 ID）": result["job_id"], "抽样运行 ID": result["run_id"]}
    issues = []
    seen = set()
    for row, cells in _sheet_rows(archive, sheets[name]):
        field = _read_cell(cells.get("A"), strings).text
        if field not in expected:
            continue
        value = _read_cell(cells.get("B"), strings)
        if field in seen or value.kind != "str" or value.text != expected[field]:
            issues.append(_issue(name, row, "", "wrong_workbook", f"{field} 与当前已发布抽样不一致"))
        seen.add(field)
    for row, field in enumerate(expected, 2):
        if field not in seen:
            issues.append(_issue(name, row, "", "wrong_workbook", f"找不到 {field}"))
    return issues


def _group_refill(archive, path, sheet, group, points, job_id, codes, strings, dates, epoch1904, located, accepted):
    columns = ("job_id", "point_id", "review_group", "reference_code", "image_date", "notes")
    required = columns[:4]
    rows = _sheet_rows(archive, path)
    number, cells = next(rows, (0, {}))
    header = {}
    for column, element in cells.items():
        name = _read_cell(element, strings).text
        if name in columns:
            if name in header:
                return [_issue(sheet, number, "", "invalid_header", f"列名重复：{name}")]
            header[name] = column
    missing = [name for name in required if name not in header]
    if number != 1 or missing:
        return [_issue(sheet, 1, "", "invalid_header", f"缺少解译列：{', '.join(missing or required)}")]

    issues = []
    for number, cells in rows:
        row = {name: _read_cell(cells.get(header.get(name)), strings) for name in columns}
        if not any(cell.kind in ("formula", "e") or cell.text.strip() for cell in row.values()):
            continue
        point_id = row["point_id"].text
        point = points.get(point_id)
        if point_id and point_id in located:
            issues.append(_issue(sheet, number, point_id, "duplicate_point", "点号重复"))
            continue
        if point_id:
            located.add(point_id)
        if row["job_id"].kind != "str" or row["job_id"].text != job_id:
            issues.append(_issue(sheet, number, point_id, "wrong_job", "任务 ID 与当前任务不一致"))
            continue
        if point is None or row["point_id"].kind != "str":
            issues.append(_issue(sheet, number, point_id, "unknown_point", "点号为空或不在当前抽样结果中"))
            continue
        if point["review_group"] != group or row["review_group"].text != group:
            issues.append(_issue(sheet, number, point_id, "wrong_group", "工作表或解译组与已保存的核验计划不一致"))
            continue
        try:
            reference = _reference(row["reference_code"], codes)
        except ValueError as error:
            issues.append(_issue(sheet, number, point_id, "invalid_reference", str(error)))
            continue
        if reference is None and point["required"]:
            issues.append(_issue(sheet, number, point_id, "missing_required", "必填点缺少参考地类"))
            continue
        try:
            annotations = {field: _annotation(row[field], field, dates, epoch1904) for field in columns[-2:]}
        except ValueError as error:
            issues.append(_issue(sheet, number, point_id, "invalid_annotation", str(error)))
            continue
        accepted[point_id] = {"point_id": point_id, "reference_code": reference, **annotations}
    return issues


def read_interpretation(path: Path, result, plan, legend):
    """Validate the returned workbook against the published points and fixed review plan."""
    if plan.get("sample_run_id") != result["run_id"]:
        raise ValueError("核验计划与当前已发布抽样不一致")
    plan = make_plan(result, plan["parameters"], plan)
    points = {point["point_id"]: point for point in plan["points"]}
    codes = {entry["code"] for entry in legend}
    located = set()
    accepted = {}
    try:
        with ZipFile(path) as archive:
            sheets, strings, dates, epoch1904 = _workbook_parts(archive)
            issues = _check_workbook_identity(archive, sheets, strings, result)
            for group, sheet in GROUPS.items():
                if sheet not in sheets:
                    issues.append(_issue(sheet, 1, "", "missing_sheet", "找不到原解译工作表"))
                    continue
                issues.extend(_group_refill(archive, sheets[sheet], sheet, group, points, result["job_id"],
                                            codes, strings, dates, epoch1904, located, accepted))
    except (BadZipFile, ET.ParseError, KeyError, ValueError, RuntimeError) as error:
        raise ValueError(f"无法读取 Excel 解译工作簿：{error}") from error

    original_rows = Counter()
    for point_id, point in points.items():
        group = point["review_group"]
        original_rows[group] += 1
        if point["required"] and point_id not in located:
            issues.append(_issue(GROUPS[group], original_rows[group] + 1, point_id, "missing_required",
                                 "必填点整行缺失，所列行号为导出模板中的位置"))
    if issues:
        return {"issues": issues}

    records = [accepted.get(point_id, {"point_id": point_id, "reference_code": None, "image_date": "", "notes": ""})
               for point_id in points]
    labelled = sum(record["reference_code"] is not None for record in records)
    return {"issues": [], "interpretation": {
        "version": 1, "sample_run_id": result["run_id"], "records": records,
        "labelled": labelled, "mode": "full" if labelled == len(records) else "random",
    }}
