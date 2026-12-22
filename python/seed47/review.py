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
# Kept for callers that inspect the legacy v1 export schema. New packages use
# the Chinese visible columns below plus the hidden technical columns.
POINT_COLUMNS = (
    "job_id", "point_id", "rank", "longitude", "latitude", "row", "col",
    "product_code", "layer", "risk_group", "risk", "review_group", "required",
    "reference_code", "image_date", "notes",
)
PACKAGE_NAME = "sample_package.zip"
PLAN_VERSION = 1
INSTRUCTIONS_SHEET = "说明"
LEGEND_SHEET = "图例"

# Human-facing columns, in order. "解译地类（下拉选择）" is column E.
VISIBLE_COLUMNS = (
    ("point_id", "样点 ID"),
    ("required_text", "必须解译"),
    ("product_code", "产品编码"),
    ("product_name", "产品地类"),
    ("interpretation", "解译地类（下拉选择）"),
    ("image_date", "影像日期"),
    ("notes", "备注"),
)

# Machine-facing columns stay in each risk sheet, hidden from interpretation.
HIDDEN_COLUMNS = (
    ("job_id", "job_id"),
    ("review_group", "review_group"),
    ("rank", "rank"),
    ("row", "row"),
    ("col", "col"),
    ("layer", "layer"),
    ("risk", "risk"),
    ("risk_group", "risk_group"),
    ("longitude", "longitude"),
    ("latitude", "latitude"),
)

_STYLE_HEADER = 1
_STYLE_READONLY = 2
_STYLE_INPUT = 3
_STYLE_ANNOTATION = 4
_ROW_STYLES = (
    _STYLE_READONLY, _STYLE_READONLY, _STYLE_READONLY, _STYLE_READONLY,
    _STYLE_INPUT, _STYLE_ANNOTATION, _STYLE_ANNOTATION,
    *(_STYLE_READONLY for _ in HIDDEN_COLUMNS),
)
_ROW_WIDTHS = (22, 10, 10, 20, 26, 14, 32, 38, 14, 8, 8, 8, 8, 10, 10, 14, 14)

# Excel/OOXML writes a literal "_xHHHH_" sequence as "_x005F_xHHHH_" so that
# readers do not mistake user text for the ST_Xstring escape syntax.
_OOXML_ESCAPE = re.compile(r"_x([0-9A-Fa-f]{4})_")


def _escape_text(value):
    return _OOXML_ESCAPE.sub(r"_x005F_x\1_", value)


def _decode_text(value):
    return _OOXML_ESCAPE.sub(lambda match: chr(int(match[1], 16)), value)


def _column_name(index):
    name = ""
    index += 1
    while index:
        index, remainder = divmod(index - 1, 26)
        name = chr(ord("A") + remainder) + name
    return name


def _ratio(value):
    return type(value) in (int, float) and 0 <= value <= 1


def _legend_maps(legend, *, require_unique_names=True):
    """Return code->name and trimmed-name->code maps for the task legend."""
    if not isinstance(legend, list):
        raise ValueError("图例须为本次任务图例的列表。")
    by_code = {}
    by_name = {}
    for index, entry in enumerate(legend, 1):
        if not isinstance(entry, dict):
            raise ValueError(f"图例第 {index} 项格式无效。")
        code, name = entry.get("code"), entry.get("name")
        if type(code) is not int:
            raise ValueError(f"图例第 {index} 项的地类编码须为整数。")
        if not isinstance(name, str):
            raise ValueError(f"图例第 {index} 项的地类名称须为文字。")
        name = name.strip()
        if not name:
            raise ValueError(f"图例第 {index} 项的地类名称不能为空。")
        if require_unique_names and name in by_name:
            raise ValueError(f"图例中的地类名称去空格后须唯一，重复名称：{name}")
        if code in by_code:
            raise ValueError(f"图例中的地类编码须唯一，重复编码：{code}")
        by_code[code] = name
        by_name[name] = code
    return by_code, by_name


def _parameters(value):
    low, high = value.get("t_low"), value.get("t_review")
    mode = value.get("review_mode")
    if not (_ratio(low) and _ratio(high) and low < high and mode in ("random", "full")):
        raise ValueError("请检查核验方式和风险上限，须满足 0 ≤ 低风险上限 < 中风险上限 ≤ 1。")
    parameters = {"t_low": low, "t_review": high, "review_mode": mode}
    if mode == "random":
        ratios = value.get("review_ratios")
        if not isinstance(ratios, dict) or not all(_ratio(ratios.get(group)) for group in ("low", "medium")):
            raise ValueError("低风险和中风险核验比例须在 0 到 1 之间。")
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
        raise ValueError("请检查目标样点数是否与实际样点数一致，且在 1 到 800 之间。")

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


@dataclass(frozen=True)
class _Sheet:
    """One worksheet with the optional styling needed by the review export."""

    name: str
    rows: list
    widths: tuple
    filter_header: bool = False
    data_styles: tuple = ()
    header_style: int = 0
    hidden_columns: frozenset = frozenset()
    validations: tuple = ()
    readonly_ranges: tuple = ()
    protected: bool = False
    hidden: bool = False


def _as_sheet(sheet):
    if isinstance(sheet, _Sheet):
        return sheet
    name, rows, widths, filter_header = sheet
    return _Sheet(name, rows, widths, filter_header)


def _styles_xml():
    root = ET.Element("styleSheet", xmlns=_SHEET_NS)

    fonts = ET.SubElement(root, "fonts", count="2")
    for bold in (False, True):
        font = ET.SubElement(fonts, "font")
        if bold:
            ET.SubElement(font, "b")
        ET.SubElement(font, "sz", val="11")
        ET.SubElement(font, "name", val="Calibri")
        ET.SubElement(font, "family", val="2")

    fills = ET.SubElement(root, "fills", count="5")
    for pattern in ("none", "gray125"):
        fill = ET.SubElement(fills, "fill")
        ET.SubElement(fill, "patternFill", patternType=pattern)
    for color in ("FFD9E1F2", "FFF2F2F2", "FFFFFF00"):
        fill = ET.SubElement(fills, "fill")
        pattern = ET.SubElement(fill, "patternFill", patternType="solid")
        ET.SubElement(pattern, "fgColor", rgb=color)
        ET.SubElement(pattern, "bgColor", indexed="64")

    borders = ET.SubElement(root, "borders", count="2")
    plain_border = ET.SubElement(borders, "border")
    for side in ("left", "right", "top", "bottom"):
        ET.SubElement(plain_border, side)
    ET.SubElement(plain_border, "diagonal")
    thin_border = ET.SubElement(borders, "border")
    for side in ("left", "right", "top", "bottom"):
        edge = ET.SubElement(thin_border, side, style="thin")
        ET.SubElement(edge, "color", rgb="FFBFBFBF")
    ET.SubElement(thin_border, "diagonal")

    style_xfs = ET.SubElement(root, "cellStyleXfs", count="1")
    ET.SubElement(style_xfs, "xf", numFmtId="0", fontId="0", fillId="0", borderId="0")
    cell_xfs = ET.SubElement(root, "cellXfs", count="5")
    ET.SubElement(cell_xfs, "xf", numFmtId="0", fontId="0", fillId="0", borderId="0", xfId="0")
    header = ET.SubElement(cell_xfs, "xf", numFmtId="0", fontId="1", fillId="2", borderId="1",
                           xfId="0", applyFont="1", applyFill="1", applyBorder="1", applyAlignment="1")
    ET.SubElement(header, "alignment", horizontal="center", vertical="center", wrapText="1")
    for fill_id, locked in ((3, "1"), (4, "0"), (0, "0")):
        xf = ET.SubElement(cell_xfs, "xf", numFmtId="0", fontId="0", fillId=str(fill_id),
                           borderId="1", xfId="0", applyFill="1" if fill_id else "0",
                           applyBorder="1", applyProtection="1")
        ET.SubElement(xf, "protection", locked=locked)

    styles = ET.SubElement(root, "cellStyles", count="1")
    ET.SubElement(styles, "cellStyle", name="Normal", xfId="0", builtinId="0")
    ET.SubElement(root, "dxfs", count="0")
    ET.SubElement(root, "tableStyles", count="0", defaultTableStyle="TableStyleMedium2",
                  defaultPivotStyle="PivotStyleLight16")
    return _xml(root)


def _sheet(spec):
    root = ET.Element("worksheet", xmlns=_SHEET_NS)
    if spec.filter_header:
        views = ET.SubElement(root, "sheetViews")
        view = ET.SubElement(views, "sheetView", workbookViewId="0")
        ET.SubElement(view, "pane", ySplit="1", topLeftCell="A2", activePane="bottomLeft", state="frozen")
    if spec.hidden_columns:
        ET.SubElement(root, "sheetFormatPr", defaultRowHeight="15", outlineLevelCol="1")
    columns = ET.SubElement(root, "cols")
    for index, width in enumerate(spec.widths, 1):
        attributes = {"min": str(index), "max": str(index), "width": str(width), "customWidth": "1"}
        if index - 1 in spec.hidden_columns:
            attributes.update(hidden="1", outlineLevel="1")
        ET.SubElement(columns, "col", **attributes)
    sheet_data = ET.SubElement(root, "sheetData")
    for number, row in enumerate(spec.rows, 1):
        element = ET.SubElement(sheet_data, "row", r=str(number))
        for index, value in enumerate(row):
            if number == 1:
                style = spec.header_style
            else:
                style = spec.data_styles[index] if index < len(spec.data_styles) else 0
            if value is None and not style:
                continue
            address = f"{_column_name(index)}{number}"
            cell = ET.SubElement(element, "c", r=address)
            if style:
                cell.set("s", str(style))
            if value is None:
                continue
            if type(value) is bool:
                cell.set("t", "b")
                ET.SubElement(cell, "v").text = str(int(value))
            elif type(value) is float or (type(value) is int and abs(value) < 10**15):
                ET.SubElement(cell, "v").text = str(value)
            else:
                # Inline strings keep IDs, long integer codes and user text verbatim.
                cell.set("t", "inlineStr")
                text = ET.SubElement(ET.SubElement(cell, "is"), "t", {"xml:space": "preserve"})
                text.text = _escape_text(str(value))
    if spec.protected:
        # Keep the existing filter usable. Unprotect without a password for full-row sorting.
        ET.SubElement(root, "sheetProtection", sheet="1", autoFilter="0")
    if spec.filter_header:
        column_count = max(max((len(row) for row in spec.rows), default=0), len(spec.widths))
        ET.SubElement(root, "autoFilter",
                      ref=f"A1:{_column_name(column_count - 1)}{len(spec.rows)}")
    if spec.validations or spec.readonly_ranges:
        validations = ET.SubElement(root, "dataValidations",
                                    count=str(len(spec.validations) + len(spec.readonly_ranges)))
        for sqref, formula in spec.validations:
            validation = ET.SubElement(
                validations, "dataValidation", type="list", allowBlank="1", showDropDown="0",
                showInputMessage="1", showErrorMessage="1", errorStyle="stop",
                errorTitle="解译地类", error="请从下拉列表选择本次图例中的地类名称。",
                promptTitle="解译地类（下拉选择）", prompt="请从下拉列表选择地类名称；必填点不能留空。",
                sqref=sqref,
            )
            ET.SubElement(validation, "formula1").text = formula
        # Retain input validation even if the user unprotects the sheet for sorting.
        for sqref in spec.readonly_ranges:
            validation = ET.SubElement(
                validations, "dataValidation", type="custom", allowBlank="0",
                showInputMessage="0", showErrorMessage="1", errorStyle="stop",
                errorTitle="只读列", error="前四列由软件生成，不能修改。",
                sqref=sqref,
            )
            ET.SubElement(validation, "formula1").text = "FALSE()"
    return _xml(root)


def _workbook(sheets):
    specs = [_as_sheet(sheet) for sheet in sheets]
    output = BytesIO()
    with ZipFile(output, "w", compression=ZIP_DEFLATED) as archive:
        types = ET.Element("Types", xmlns=_CONTENT_NS)
        ET.SubElement(types, "Default", Extension="rels",
                      ContentType="application/vnd.openxmlformats-package.relationships+xml")
        ET.SubElement(types, "Default", Extension="xml", ContentType="application/xml")
        ET.SubElement(types, "Override", PartName="/xl/workbook.xml", ContentType=_SHEET_MIME + "sheet.main+xml")
        ET.SubElement(types, "Override", PartName="/xl/styles.xml", ContentType=_SHEET_MIME + "styles+xml")
        root_rels = ET.Element("Relationships", xmlns=_PKG_NS)
        ET.SubElement(root_rels, "Relationship", Id="rId1", Type=_RELS_NS + "/officeDocument",
                      Target="xl/workbook.xml")
        workbook = ET.Element("workbook", {"xmlns": _SHEET_NS, "xmlns:r": _RELS_NS})
        views = ET.SubElement(workbook, "bookViews")
        ET.SubElement(views, "workbookView")
        names = ET.SubElement(workbook, "sheets")
        workbook_rels = ET.Element("Relationships", xmlns=_PKG_NS)
        for index, spec in enumerate(specs, 1):
            path = f"worksheets/sheet{index}.xml"
            reference = f"rId{index}"
            attributes = {"r:id": reference}
            if spec.hidden:
                attributes["state"] = "hidden"
            ET.SubElement(names, "sheet", name=spec.name, sheetId=str(index), attrib=attributes)
            ET.SubElement(workbook_rels, "Relationship", Id=reference, Type=_RELS_NS + "/worksheet", Target=path)
            ET.SubElement(types, "Override", PartName="/xl/" + path, ContentType=_SHEET_MIME + "worksheet+xml")
            archive.writestr("xl/" + path, _sheet(spec))
        ET.SubElement(workbook_rels, "Relationship", Id=f"rId{len(specs) + 1}",
                      Type=_RELS_NS + "/styles", Target="styles.xml")
        archive.writestr("xl/styles.xml", _styles_xml())
        archive.writestr("[Content_Types].xml", _xml(types))
        archive.writestr("_rels/.rels", _xml(root_rels))
        archive.writestr("xl/workbook.xml", _xml(workbook))
        archive.writestr("xl/_rels/workbook.xml.rels", _xml(workbook_rels))
    return output.getvalue()


def _instructions(result, year, legend, plan):
    by_code, _ = _legend_maps(legend)
    settings = plan["parameters"]
    rows = [
        ("样点解译说明", None),
        ("job_id（任务 ID）", result["job_id"]),
        ("抽样运行 ID", result["run_id"]),
        ("产品年份", year),
        ("低风险上限", settings["t_low"]),
        ("中风险上限", settings["t_review"]),
        ("核验方式", "全量核验" if settings["review_mode"] == "full" else "分层随机核验"),
    ]
    if settings["review_mode"] == "random":
        rows.extend([
            ("低风险核验比例", settings["review_ratios"]["low"]),
            ("中风险核验比例", settings["review_ratios"]["medium"]),
        ])
    rows.extend([
        ("分组规则", "低风险包含低风险上限。中风险包含中风险上限。超过中风险上限为高风险。"),
        ("核验规则", "全量核验需填齐所有样点。分层随机核验时，高风险全部必填，低、中风险按原抽样层分组，每个非空组至少核验一点。"),
        ("必须解译", "“是”表示必填，“否”表示选填。"),
        ("解译地类（下拉选择）", "请在黄色输入列从下拉列表选择地类名称。必填点不能留空；选填点留空按未解译处理，不按编码 0 或正确分类处理。请勿填写整数编码、公式或图例之外的名称。"),
        ("产品地类", "由本次图例按产品编码自动匹配，仅作参考，不会预填到解译列。"),
        ("影像日期、备注", "可按需填写影像日期、判读依据及备注。"),
        ("任务与点号", "样点 ID 和隐藏的 job_id 用于对应任务与样点。可按“必须解译”筛选，导入时按样点 ID 逐一回填。"),
        ("整行排序", "如需排序，先在“审阅”中取消工作表保护（无需密码），再使用表头筛选箭头对整张表排序，保留隐藏列。请勿单独排序某一列。"),
        ("隐藏列", "job_id、review_group、rank、row、col、layer、risk、risk_group、longitude、latitude 为技术字段，默认隐藏，请勿修改。"),
        ("图例", "“图例”工作表列出本次任务的完整地类名称（去首尾空白），供下拉选择与按名称反查编码。"),
        ("地类编码", "类别名称"),
    ])
    rows.extend((code, by_code[code]) for code in by_code)
    return rows


def write_package(path: Path, result, year, legend, plan):
    by_code, _ = _legend_maps(legend)
    samples = {}
    for sample in result["points"]:
        point_id = sample.get("point_id")
        if point_id in samples:
            raise ValueError(f"抽样结果中的点号重复：{point_id}")
        samples[point_id] = sample
    reviews = {}
    for item in plan["points"]:
        point_id = item.get("point_id")
        if point_id in reviews:
            raise ValueError(f"核验计划中的点号重复：{point_id}")
        reviews[point_id] = item
    if samples.keys() != reviews.keys():
        raise ValueError("核验计划与已发布抽样的点号集合不一致。")

    grouped = {group: [] for group in GROUPS}
    for point_id, sample in samples.items():
        item = reviews[point_id]
        group = item.get("review_group")
        if group not in GROUPS:
            raise ValueError(f"点 {point_id} 的核验组无效。")
        product_code = sample.get("product_code")
        if type(product_code) is not int or product_code not in by_code:
            raise ValueError(f"本次图例缺少产品编码 {product_code!r} 的地类名称。")
        point = {**sample, **item, "job_id": result["job_id"], "product_name": by_code[product_code]}
        grouped[group].append(point)

    header = [label for _, label in VISIBLE_COLUMNS] + [label for _, label in HIDDEN_COLUMNS]
    columns = _ROW_STYLES
    sheets = []
    with ZipFile(path, "w", compression=ZIP_DEFLATED) as archive:
        for group, label in GROUPS.items():
            points = grouped[group]
            archive.writestr(f"{group}.kml", _kml(group, points))
            rows = [header]
            for point in points:
                rows.append((
                    point["point_id"],
                    "是" if point["required"] else "否",
                    point["product_code"],
                    point["product_name"],
                    None,
                    point.get("image_date"),
                    point.get("notes"),
                    *(point.get(name) for name, _ in HIDDEN_COLUMNS),
                ))
            validations = ()
            if points:
                validations = ((
                    f"E2:E{len(points) + 1}",
                    f"'{LEGEND_SHEET}'!$A$2:$A${len(by_code) + 1}",
                ),)
            sheets.append(_Sheet(
                label, rows, _ROW_WIDTHS, True, data_styles=columns, header_style=_STYLE_HEADER,
                hidden_columns=frozenset(range(len(VISIBLE_COLUMNS), len(header))),
                validations=validations, protected=True,
                readonly_ranges=((f"A2:D{len(points) + 1}",) if points else ()),
            ))
        sheets.append(_Sheet(INSTRUCTIONS_SHEET, _instructions(result, year, legend, plan), (28, 115)))
        legend_rows = [("地类名称", "编码")]
        legend_rows.extend((by_code[code], code) for code in by_code)
        sheets.append(_Sheet(LEGEND_SHEET, legend_rows, (30, 14), hidden=True))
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
    return _decode_text(text)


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


def _interpretation_name(cell, names):
    """Translate the selected 地类名称 to its legend code; blank stays None."""
    if not cell.kind or (cell.kind == "str" and not cell.text.strip()):
        return None
    if cell.kind in ("formula", "e"):
        raise ValueError("解译地类须从下拉列表选择地类名称，不能使用公式或错误值")
    if cell.kind not in ("n", "str"):
        raise ValueError("解译地类须从下拉列表选择地类名称")
    value = cell.text.strip()
    if not value:
        return None
    if value not in names:
        raise ValueError(f"解译地类不在本次图例中：{value[:80]}（请从下拉列表选择地类名称）")
    return names[value]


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


def _matches_original(cell, value):
    if isinstance(value, str):
        return cell.kind == "str" and cell.text == value
    if cell.kind not in ("n", "str"):
        return False
    try:
        return Decimal(cell.text) == value
    except InvalidOperation:
        return False


def _review_header(rows, strings, by_name):
    number, cells = next(rows, (0, {}))
    if by_name:
        columns = {label: key for key, label in VISIBLE_COLUMNS + HIDDEN_COLUMNS}
        required = list(columns)
    else:
        # Older code-based workbooks can omit descriptive columns.
        columns = {key: key for key in POINT_COLUMNS}
        required = ["job_id", "point_id", "review_group", "reference_code"]
    header = {}
    seen = set()
    for column, element in cells.items():
        label = _read_cell(element, strings).text
        if label not in columns:
            if label in POINT_COLUMNS or any(label == title for _, title in VISIBLE_COLUMNS):
                return {}, f"不能混用新版中文列和旧版英文列：{label}"
            continue
        if label in seen:
            return {}, f"列名重复：{label}"
        seen.add(label)
        key = columns[label]
        header["reference" if key in ("interpretation", "reference_code") else key] = column
    missing = [label for label in required if label not in seen]
    if number != 1 or missing:
        return {}, f"缺少解译列：{', '.join(missing or required)}"
    return header, ""


def _group_refill(rows, header, sheet, group, points, job_id, legend_maps, strings, dates, epoch1904,
                  located, accepted, reference_is_name):
    by_code, by_name = legend_maps
    labels = dict(VISIBLE_COLUMNS + HIDDEN_COLUMNS)

    issues = []
    for number, cells in rows:
        row = {name: _read_cell(cells.get(column), strings) for name, column in header.items()}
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
        # Compare by point ID, never by worksheet position. Legacy exports may omit
        # the descriptive fields, but must still carry the task and review group.
        expected = {
            "required_text": "是" if point["required"] else "否",
            "product_name": by_code[point["product_code"]],
            **{key: point[key] for key in ("product_code", "rank", "row", "col", "layer")},
        }
        changed = [labels[key] for key, value in expected.items()
                   if key in header and not _matches_original(row[key], value)]
        if changed:
            issues.append(_issue(sheet, number, point_id, "modified_original",
                                 f"只读字段与原样点不一致：{'、'.join(changed)}"))
            continue
        try:
            if reference_is_name:
                reference = _interpretation_name(row["reference"], by_name)
            else:
                reference = _reference(row["reference"], by_code)
        except ValueError as error:
            issues.append(_issue(sheet, number, point_id, "invalid_reference", str(error)))
            continue
        if reference is None and point["required"]:
            issues.append(_issue(sheet, number, point_id, "missing_required", "必填点缺少参考地类（解译地类不能留空）"))
            continue
        try:
            annotations = {field: _annotation(row.get(field, _EMPTY_CELL), field, dates, epoch1904)
                           for field in ("image_date", "notes")}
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
    samples = {point["point_id"]: point for point in result["points"]}
    points = {point["point_id"]: {**samples[point["point_id"]], **point} for point in plan["points"]}
    located = set()
    accepted = {}
    try:
        with ZipFile(path) as archive:
            sheets, strings, dates, epoch1904 = _workbook_parts(archive)
            issues = _check_workbook_identity(archive, sheets, strings, result)
            # Detect the layout once for the entire workbook before interpreting any cell.
            groups = []
            by_name = LEGEND_SHEET in sheets
            for group, sheet in GROUPS.items():
                if sheet not in sheets:
                    issues.append(_issue(sheet, 1, "", "missing_sheet", "找不到原解译工作表"))
                    continue
                rows = _sheet_rows(archive, sheets[sheet])
                header, error = _review_header(rows, strings, by_name)
                if error:
                    issues.append(_issue(sheet, 1, "", "invalid_header", error))
                else:
                    groups.append((group, sheet, rows, header))
            if issues:
                return {"issues": issues}
            legend_maps = _legend_maps(legend, require_unique_names=by_name)
            for group, sheet, rows, header in groups:
                issues.extend(_group_refill(rows, header, sheet, group, points, result["job_id"],
                                            legend_maps, strings, dates, epoch1904, located, accepted, by_name))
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
