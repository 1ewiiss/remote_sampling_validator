"""Seed 47 interpretation package export and import fixtures (stdlib only)."""

from io import BytesIO
import posixpath
import re
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest import mock
from xml.etree import ElementTree as ET
from zipfile import ZIP_DEFLATED, ZipFile

from python.seed47 import review


NS = "http://schemas.openxmlformats.org/spreadsheetml/2006/main"
DOC_REL_NS = "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
XML_SPACE = "{http://www.w3.org/XML/1998/namespace}space"
OOXML_ESCAPE = re.compile(r"_x([0-9A-Fa-f]{4})_")

ET.register_namespace("", NS)


def _q(name):
    return f"{{{NS}}}{name}"


LEGEND = [
    {"code": 1, "name": "永久水体"},
    {"code": 2, "name": "森林"},
    {"code": 3, "name": " 草地 "},
    {"code": 4, "name": "未使用类"},
]
PARAMETERS = {
    "t_low": 0.1, "t_review": 0.5, "review_mode": "random",
    "review_ratios": {"low": 0.5, "medium": 0.0},
}
PRODUCT_NAMES = {1: "永久水体", 2: "森林", 3: "草地"}
NAME_CODES = {"永久水体": 1, "森林": 2, "草地": 3}


def _build_result():
    risks = [0.01, 0.02, 0.03, 0.04, 0.2, 0.3, 0.6, 0.7, 0.8]
    product_codes = [1, 2, 3, 1, 2, 1, 3, 2, 1]
    points = []
    for rank, (risk, product_code) in enumerate(zip(risks, product_codes), 1):
        points.append({
            "point_id": f"JOB-1-P{rank:04d}",
            "rank": rank,
            "layer": 0 if rank <= 6 else 1,
            "product_code": product_code,
            "row": (rank - 1) // 2,
            "col": (rank - 1) % 2,
            "risk": risk,
            "risk_group": rank % 3,
            "pixel_index": rank - 1,
        })
    return {
        "job_id": "JOB-1",
        "run_id": "RUN-1",
        "seed": 47,
        "budget": len(points),
        "grid": {
            "width": 10, "height": 10, "crs": "EPSG:32647",
            "transform": [10, 0, 500000, 0, -10, 4100000],
            "valid_pixel_count": 250,
        },
        "points": points,
        "layers": [
            {"layer": 0, "N_h": 150, "n_h": 6},
            {"layer": 1, "N_h": 100, "n_h": 3},
        ],
    }


def _build_plan(result, parameters):
    coordinates = [(100.0 + index * 0.001, 30.0 + index * 0.0005)
                   for index in range(len(result["points"]))]
    with mock.patch.object(review, "_wgs84_centers", return_value=coordinates):
        return review.make_plan(result, parameters)


def _export(directory, result, plan, legend, year=2018):
    package = Path(directory) / "sample_package.zip"
    review.write_package(package, result, year, legend, plan)
    with ZipFile(package) as archive:
        return {name: archive.read(name) for name in archive.namelist()}


def _xlsx_parts(blob):
    with ZipFile(BytesIO(blob)) as archive:
        return {name: archive.read(name) for name in archive.namelist()}


def _xlsx_blob(parts):
    output = BytesIO()
    with ZipFile(output, "w", compression=ZIP_DEFLATED) as archive:
        for name, data in parts.items():
            archive.writestr(name, data)
    return output.getvalue()


def _workbook_sheets(parts):
    workbook = ET.fromstring(parts["xl/workbook.xml"])
    relationships = ET.fromstring(parts["xl/_rels/workbook.xml.rels"])
    targets = {item.attrib["Id"]: item.attrib["Target"] for item in relationships}
    sheets = []
    for sheet in workbook.findall(f"{{{NS}}}sheets/{{{NS}}}sheet"):
        target = targets[sheet.attrib[f"{{{DOC_REL_NS}}}id"]]
        path = target.lstrip("/") if target.startswith("/") else posixpath.join("xl", target)
        sheets.append((sheet.attrib["name"], sheet.attrib.get("state", "visible"),
                       posixpath.normpath(path)))
    return sheets


def _sheet_path(parts, name):
    for sheet_name, _, path in _workbook_sheets(parts):
        if sheet_name == name:
            return path
    raise KeyError(name)


def _root(parts, name):
    return ET.fromstring(parts[_sheet_path(parts, name)])


def _store_root(parts, name, root):
    parts[_sheet_path(parts, name)] = ET.tostring(root, encoding="utf-8", xml_declaration=True)


def _rows(root):
    rows = []
    sheet_data = root.find(_q("sheetData"))
    for index, row in enumerate(sheet_data.findall(_q("row")), 1):
        cells = {}
        for cell in row.findall(_q("c")):
            cells[cell.attrib["r"].rstrip("0123456789")] = cell
        rows.append((int(row.attrib.get("r", index)), cells))
    return rows


def _raw_text(cell):
    if cell is None:
        return ""
    if cell.attrib.get("t") == "inlineStr":
        inline = cell.find(_q("is"))
        if inline is None:
            return ""
        return "".join(part.text or "" for part in inline.findall(_q("t")))
    return cell.findtext(_q("v")) or ""


def _decoded(cell):
    return OOXML_ESCAPE.sub(lambda match: chr(int(match[1], 16)), _raw_text(cell))


def _header_text(root):
    _, cells = _rows(root)[0]
    return {column: _decoded(element) for column, element in cells.items()}


def _labels_in_order(root):
    header = _header_text(root)
    return [header[column] for column in sorted(header, key=_column_index)]


def _column_index(column):
    value = 0
    for character in column:
        value = value * 26 + ord(character) - ord("A") + 1
    return value


def _table(root):
    header = _header_text(root)
    records = []
    for number, cells in _rows(root)[1:]:
        records.append({
            "row": number,
            "cells": cells,
            "text": {name: _decoded(cells.get(column)) for column, name in header.items()},
        })
    return records


def _point_rows(root):
    header = _header_text(root)
    point_column = next(column for column, name in header.items()
                        if name in ("样点 ID", "point_id"))
    result = {}
    for number, cells in _rows(root)[1:]:
        point_id = _decoded(cells.get(point_column))
        if point_id:
            result[point_id] = number
    return result


def _column_for(root, label):
    return next(column for column, name in _header_text(root).items() if name == label)


def _row_element(root, number):
    for row in root.find(_q("sheetData")).findall(_q("row")):
        if int(row.attrib["r"]) == number:
            return row
    raise KeyError(number)


def _escape_literal(text):
    return OOXML_ESCAPE.sub(r"_x005F_x\1_", text)


def _set_string(root, number, column, value):
    row = _row_element(root, number)
    target = next((cell for cell in row.findall(_q("c"))
                   if cell.attrib["r"].rstrip("0123456789") == column), None)
    if target is None:
        target = ET.SubElement(row, _q("c"), r=f"{column}{number}")
    target.attrib.pop("t", None)
    for child in list(target):
        target.remove(child)
    target.set("t", "inlineStr")
    text = ET.SubElement(ET.SubElement(target, _q("is")), _q("t"))
    text.set(XML_SPACE, "preserve")
    text.text = _escape_literal(value)


def _reverse_data_rows(root):
    sheet_data = root.find(_q("sheetData"))
    rows = list(sheet_data.findall(_q("row")))
    header, data = rows[0], rows[1:]
    data.reverse()
    for row in rows:
        sheet_data.remove(row)
    for number, row in enumerate([header, *data], 1):
        row.set("r", str(number))
        for cell in row.findall(_q("c")):
            cell.set("r", cell.attrib["r"].rstrip("0123456789") + str(number))
        sheet_data.append(row)


class ReviewPackageTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.result = _build_result()
        cls.plan = _build_plan(cls.result, PARAMETERS)
        cls.plan_by_id = {item["point_id"]: item for item in cls.plan["points"]}
        cls.required_ids = [item["point_id"] for item in cls.plan["points"] if item["required"]]

    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)

    def export(self, *, result=None, plan=None, legend=None):
        return _export(self.root, result or self.result, plan or self.plan,
                       legend or LEGEND)

    def test_visible_chinese_columns_hidden_technical_columns_and_full_filter(self):
        parts = _xlsx_parts(self.export()["interpretation.xlsx"])
        visible = [label for _, label in review.VISIBLE_COLUMNS]
        hidden = [label for _, label in review.HIDDEN_COLUMNS]
        for label in review.GROUPS.values():
            root = _root(parts, label)
            labels = _labels_in_order(root)
            self.assertEqual(labels[:len(visible)], visible)
            self.assertEqual(set(labels[len(visible):]), set(hidden))
            self.assertIn("job_id", labels)
            self.assertIn("row", labels)
            self.assertIn("col", labels)
            self.assertIn("layer", labels)
            self.assertIn("risk", labels)
            self.assertIn("review_group", labels)
            self.assertNotIn("reference_code", labels)

            hidden_indexes = set()
            for column in root.findall(f"{{{NS}}}cols/{{{NS}}}col"):
                if column.attrib.get("hidden") == "1":
                    hidden_indexes.update(range(int(column.attrib["min"]) - 1,
                                                int(column.attrib["max"])))
            self.assertEqual(hidden_indexes, set(range(len(visible), len(labels))))

            pane = root.find(f"{{{NS}}}sheetViews/{{{NS}}}sheetView/{{{NS}}}pane")
            self.assertIsNotNone(pane)
            self.assertEqual(pane.attrib["state"], "frozen")
            self.assertEqual(pane.attrib["ySplit"], "1")

            rows = _rows(root)
            last_column = sorted(_header_text(root), key=_column_index)[-1]
            self.assertEqual(root.find(_q("autoFilter")).attrib["ref"],
                             f"A1:{last_column}{len(rows)}")

        # The filter header is human-readable and true/false is localized.
        records = _table(_root(parts, "低风险"))
        self.assertTrue(records)
        for record in records:
            required = self.plan_by_id[record["text"]["样点 ID"]]["required"]
            self.assertEqual(record["text"]["必须解译"], "是" if required else "否")

    def test_dropdown_validation_references_hidden_legend_sheet(self):
        parts = _xlsx_parts(self.export()["interpretation.xlsx"])
        sheets = _workbook_sheets(parts)
        names = [item[0] for item in sheets]
        self.assertEqual(names[:3], list(review.GROUPS.values()))
        self.assertIn("说明", names)
        self.assertIn("图例", names)
        self.assertEqual(next(state for name, state, _ in sheets if name == "图例"), "hidden")

        legend_root = _root(parts, "图例")
        legend_rows = _rows(legend_root)
        listed = [_decoded(cells.get("A")) for _, cells in legend_rows[1:]]
        self.assertEqual(listed, ["永久水体", "森林", "草地", "未使用类"])
        self.assertEqual([_decoded(cells.get("B")) for _, cells in legend_rows[1:]],
                         ["1", "2", "3", "4"])

        for label in review.GROUPS.values():
            root = _root(parts, label)
            rows = _rows(root)
            validations = root.findall(
                f"{{{NS}}}dataValidations/{{{NS}}}dataValidation")
            listed_validations = [item for item in validations
                                  if item.attrib.get("type") == "list"]
            self.assertEqual(len(listed_validations), 1)
            validation = listed_validations[0]
            self.assertEqual(validation.attrib["type"], "list")
            self.assertEqual(validation.attrib.get("allowBlank"), "1")
            self.assertNotEqual(validation.attrib.get("showDropDown"), "1")
            self.assertEqual(validation.attrib["sqref"], f"E2:E{len(rows)}")
            formula = validation.find(_q("formula1")).text
            self.assertIn("图例", formula)
            self.assertTrue(formula.endswith("$A$2:$A$5"), formula)
            readonly = [item for item in validations
                        if item.attrib.get("type") == "custom"]
            if len(rows) > 1:
                self.assertEqual([item.attrib["sqref"] for item in readonly],
                                 [f"A2:D{len(rows)}"])
            else:
                self.assertEqual(readonly, [])

        self.assertIsNone(_root(parts, "说明").find(
            f"{{{NS}}}dataValidations/{{{NS}}}dataValidation"))

    def test_styles_have_header_readonly_and_yellow_input_cells(self):
        parts = _xlsx_parts(self.export()["interpretation.xlsx"])
        self.assertIn("xl/styles.xml", parts)
        styles = ET.fromstring(parts["xl/styles.xml"])
        cell_xfs = styles.findall(f"{{{NS}}}cellXfs/{{{NS}}}xf")
        fills = styles.findall(f"{{{NS}}}fills/{{{NS}}}fill")
        fonts = styles.findall(f"{{{NS}}}fonts/{{{NS}}}font")

        def cell_xf(root, row_number, column):
            cell = next(cell for cell in _row_element(root, row_number).findall(_q("c"))
                        if cell.attrib["r"].rstrip("0123456789") == column)
            return cell_xfs[int(cell.attrib.get("s", "0"))]

        def fill_color(xf):
            pattern = fills[int(xf.attrib["fillId"])].find(_q("patternFill"))
            color = pattern.find(_q("fgColor"))
            return color.attrib.get("rgb") if color is not None else None

        root = _root(parts, "低风险")
        yellow = cell_xf(root, 2, "E")
        readonly = cell_xf(root, 2, "A")
        header = cell_xf(root, 1, "A")
        annotation = cell_xf(root, 2, "F")
        self.assertEqual(fill_color(yellow), "FFFFFF00")
        self.assertEqual(yellow.find(_q("protection")).attrib["locked"], "0")
        self.assertEqual(fill_color(readonly), "FFF2F2F2")
        self.assertEqual(readonly.find(_q("protection")).attrib["locked"], "1")
        self.assertEqual(fill_color(header), "FFD9E1F2")
        self.assertIsNotNone(fonts[int(header.attrib["fontId"])].find(_q("b")))
        self.assertEqual(annotation.find(_q("protection")).attrib["locked"], "0")

        # The styled input cell exists for every data row even while empty.
        for record in _table(root):
            cell = record["cells"].get("E")
            self.assertIsNotNone(cell)
            self.assertEqual(_raw_text(cell), "")
            self.assertEqual(cell.attrib.get("s"), "3")

        for label in review.GROUPS.values():
            sheet = _root(parts, label)
            protection = sheet.find(_q("sheetProtection"))
            self.assertEqual(protection.get("sheet"), "1")
            self.assertEqual(protection.get("autoFilter"), "0")
            self.assertNotIn("password", protection.attrib)
            for col in "ABCD":
                xf = cell_xf(sheet, 2, col)
                self.assertEqual(xf.find(_q("protection")).get("locked"), "1")
        validations = root.find(_q("dataValidations")).findall(_q("dataValidation"))
        custom = [item for item in validations if item.attrib.get("type") == "custom"]
        self.assertEqual(len(custom), 1)
        self.assertEqual(custom[0].attrib["sqref"], f"A2:D{len(_rows(root))}")
        self.assertEqual(custom[0].attrib["allowBlank"], "0")
        self.assertEqual(custom[0].attrib["errorStyle"], "stop")
        self.assertEqual(custom[0].attrib["errorTitle"], "只读列")
        self.assertEqual(custom[0].find(_q("formula1")).text, "FALSE()")
        lists = [item for item in validations if item.attrib.get("type") == "list"]
        self.assertEqual([item.attrib["sqref"] for item in lists],
                         [f"E2:E{len(_rows(root))}"])

    def test_product_names_are_matched_and_interpretation_is_never_prefilled(self):
        parts = _xlsx_parts(self.export()["interpretation.xlsx"])
        for label in review.GROUPS.values():
            for record in _table(_root(parts, label)):
                text = record["text"]
                product_code = int(text["产品编码"])
                self.assertEqual(text["产品地类"], PRODUCT_NAMES[product_code])
                self.assertEqual(text["解译地类（下拉选择）"], "")
                self.assertEqual(text["影像日期"], "")
                self.assertEqual(text["备注"], "")

    def test_empty_group_keeps_only_header_and_empty_kml(self):
        parameters = {"t_low": 0.95, "t_review": 1.0, "review_mode": "full"}
        plan = _build_plan(self.result, parameters)
        members = self.export(plan=plan)
        parts = _xlsx_parts(members["interpretation.xlsx"])
        for group in ("medium", "high"):
            root = _root(parts, review.GROUPS[group])
            rows = _rows(root)
            self.assertEqual(len(rows), 1)
            self.assertEqual(_labels_in_order(root)[:5], [
                "样点 ID", "必须解译", "产品编码", "产品地类", "解译地类（下拉选择）"])
            self.assertIsNone(root.find(
                f"{{{NS}}}dataValidations/{{{NS}}}dataValidation"))
            kml = ET.fromstring(members[f"{group}.kml"])
            self.assertEqual(kml.findall(".//{*}Placemark"), [])
            self.assertEqual(len(kml.findall(".//{*}Document")), 1)
        low = _root(parts, "低风险")
        self.assertEqual(len(_rows(low)), 10)
        self.assertEqual(low.findall(f"{{{NS}}}dataValidations/{{{NS}}}dataValidation")[0]
                         .attrib["sqref"], "E2:E10")

    def test_instructions_keep_identity_and_legend_without_seed_wording(self):
        parts = _xlsx_parts(self.export()["interpretation.xlsx"])
        rows = _rows(_root(parts, "说明"))
        pairs = [(_decoded(cells.get("A")), _decoded(cells.get("B")))
                 for _, cells in rows]
        mapping = dict(pairs)
        self.assertEqual(mapping["job_id（任务 ID）"], "JOB-1")
        self.assertEqual(mapping["抽样运行 ID"], "RUN-1")
        self.assertEqual(mapping["地类编码"], "类别名称")
        self.assertEqual(mapping["1"], "永久水体")
        self.assertEqual(mapping["2"], "森林")
        self.assertEqual(mapping["3"], "草地")
        self.assertEqual(mapping["4"], "未使用类")
        self.assertNotIn("核验种子", mapping)
        everything = "\n".join(value for pair in pairs for value in pair)
        self.assertNotIn("种子", everything)
        self.assertNotIn(self.plan["audit_seed"], everything)

    def test_roundtrip_after_full_row_sort_and_optional_blank(self):
        parts = _xlsx_parts(self.export()["interpretation.xlsx"])
        expected = {}
        names = ["森林", "永久水体", "草地"]
        filled = 0
        original_order = {}
        for label in review.GROUPS.values():
            root = _root(parts, label)
            original_order[label] = [record["text"]["样点 ID"]
                                     for record in _table(root)]
            _reverse_data_rows(root)
            self.assertEqual([record["text"]["样点 ID"] for record in _table(root)],
                             list(reversed(original_order[label])))
            reference_column = _column_for(root, "解译地类（下拉选择）")
            for record in _table(root):
                point_id = record["text"]["样点 ID"]
                if self.plan_by_id[point_id]["required"]:
                    name = names[filled % len(names)]
                    _set_string(root, record["row"], reference_column, name)
                    expected[point_id] = NAME_CODES[name]
                    filled += 1
            _store_root(parts, label, root)

        workbook = self.root / "sorted_interpretation.xlsx"
        workbook.write_bytes(_xlsx_blob(parts))
        output = review.read_interpretation(workbook, self.result, self.plan, LEGEND)
        self.assertEqual(output["issues"], [])
        interpretation = output["interpretation"]
        self.assertEqual([record["point_id"] for record in interpretation["records"]],
                         [point["point_id"] for point in self.result["points"]])
        for record in interpretation["records"]:
            point_id = record["point_id"]
            if point_id in expected:
                self.assertEqual(record["reference_code"], expected[point_id])
            else:
                self.assertIsNone(record["reference_code"])
        self.assertEqual(interpretation["labelled"], len(self.required_ids))
        self.assertEqual(interpretation["mode"], "random")
        self.assertEqual(len(expected), len(self.required_ids))
        # At least one manual choice differs from the product class.
        self.assertTrue(any(expected[point_id] !=
                            next(point["product_code"] for point in self.result["points"]
                                 if point["point_id"] == point_id)
                            for point_id in expected))

    def test_import_rejects_changes_after_unprotecting(self):
        for column, text, issue in (("A", "unknown", "unknown_point"),
                                    ("B", "已修改", "modified_original"),
                                    ("C", "999", "modified_original"),
                                    ("D", "已修改", "modified_original"),
                                    ("H", "wrong-job", "wrong_job"),
                                    ("I", "wrong-group", "wrong_group"),
                                    ("J", "999", "modified_original")):
            with self.subTest(column=column):
                parts = _xlsx_parts(self.export()["interpretation.xlsx"])
                root = _root(parts, "高风险")
                root.remove(root.find(_q("sheetProtection")))
                _set_string(root, 2, column, text)
                _store_root(parts, "高风险", root)
                output = review.read_interpretation(BytesIO(_xlsx_blob(parts)), self.result, self.plan, LEGEND)
                self.assertTrue(any(item["sheet"] == "高风险" and item["row"] == 2
                                    and item["code"] == issue for item in output["issues"]))

    def test_import_requires_identity_headers(self):
        for field in ("job_id", "review_group", "产品编码", "产品地类", "必须解译"):
            with self.subTest(field=field):
                parts = _xlsx_parts(self.export()["interpretation.xlsx"])
                root = _root(parts, "低风险")
                _set_string(root, 1, _column_for(root, field), "")
                _store_root(parts, "低风险", root)
                output = review.read_interpretation(BytesIO(_xlsx_blob(parts)), self.result, self.plan, LEGEND)
                self.assertEqual(output["issues"][0]["code"], "invalid_header")
                self.assertIn(field, output["issues"][0]["message"])

    def test_missing_required_and_invalid_names_report_sheet_row_and_point(self):
        parts = _xlsx_parts(self.export()["interpretation.xlsx"])
        by_group = {group: [item for item in self.plan["points"]
                            if item["review_group"] == group and item["required"]]
                    for group in review.GROUPS}
        targets = {group: candidates[0]["point_id"]
                   for group, candidates in by_group.items()}
        rows_before = {}
        for group, label in review.GROUPS.items():
            root = _root(parts, label)
            rows_before[group] = _point_rows(root)[targets[group]]
            if group == "medium":
                _set_string(root, rows_before[group],
                            _column_for(root, "解译地类（下拉选择）"), "不存在的地类")
            elif group == "high":
                _set_string(root, rows_before[group],
                            _column_for(root, "解译地类（下拉选择）"), "1")
            _store_root(parts, label, root)

        workbook = self.root / "invalid_interpretation.xlsx"
        workbook.write_bytes(_xlsx_blob(parts))
        output = review.read_interpretation(workbook, self.result, self.plan, LEGEND)
        issues = output["issues"]
        self.assertTrue(issues)
        self.assertNotIn("interpretation", output)
        self.assertTrue(all(issue["sheet"] in review.GROUPS.values() for issue in issues))
        self.assertTrue(all(isinstance(issue["row"], int) and issue["row"] >= 2
                            for issue in issues))
        self.assertTrue(all(issue["point_id"] for issue in issues))

        def find(point_id):
            return next(issue for issue in issues if issue["point_id"] == point_id)

        missing = find(targets["low"])
        self.assertEqual(missing["code"], "missing_required")
        self.assertEqual(missing["sheet"], "低风险")
        self.assertEqual(missing["row"], rows_before["low"])
        invalid = find(targets["medium"])
        self.assertEqual(invalid["code"], "invalid_reference")
        self.assertEqual(invalid["sheet"], "中风险")
        self.assertEqual(invalid["row"], rows_before["medium"])
        self.assertIn("不存在的地类", invalid["message"])
        numeric = find(targets["high"])
        self.assertEqual(numeric["code"], "invalid_reference")
        self.assertEqual(numeric["sheet"], "高风险")
        self.assertEqual(numeric["row"], rows_before["high"])
        self.assertIn("1", numeric["message"])

    def test_rejects_mixed_headers_even_when_class_names_are_codes(self):
        legend = [dict(entry, name=str(5 - entry["code"])) for entry in LEGEND]
        for column, label in (("E", "reference_code"), ("A", "point_id"), ("C", "product_code")):
            with self.subTest(column=column):
                parts = _xlsx_parts(self.export(legend=legend)["interpretation.xlsx"])
                root = _root(parts, "中风险")
                _set_string(root, 1, column, label)
                _store_root(parts, "中风险", root)
                output = review.read_interpretation(BytesIO(_xlsx_blob(parts)), self.result, self.plan, legend)
                self.assertNotIn("interpretation", output)
                self.assertEqual(output["issues"][0]["code"], "invalid_header")
                self.assertEqual(output["issues"][0]["sheet"], "中风险")

    def test_rejects_chinese_sheet_without_legend_sheet(self):
        parts = _xlsx_parts(self.export()["interpretation.xlsx"])
        workbook = ET.fromstring(parts["xl/workbook.xml"])
        sheets = workbook.find(_q("sheets"))
        sheets.remove(next(sheet for sheet in sheets if sheet.get("name") == "图例"))
        parts["xl/workbook.xml"] = ET.tostring(workbook)
        output = review.read_interpretation(BytesIO(_xlsx_blob(parts)), self.result, self.plan, LEGEND)
        self.assertEqual(output["issues"][0]["code"], "invalid_header")

    def test_legacy_english_reference_code_workbook_still_imports(self):
        by_code, _ = review._legend_maps(LEGEND)
        codes = list(by_code)
        legacy_header = ("job_id", "point_id", "review_group", "reference_code",
                         "image_date", "notes")
        expected = {}
        sheets = []
        for index, (group, label) in enumerate(review.GROUPS.items()):
            rows = [legacy_header]
            for offset, sample in enumerate(
                    [point for point in self.result["points"]
                     if self.plan_by_id[point["point_id"]]["review_group"] == group]):
                item = self.plan_by_id[sample["point_id"]]
                reference = codes[(index + offset) % len(codes)] if item["required"] else None
                if reference is not None:
                    expected[sample["point_id"]] = reference
                rows.append((self.result["job_id"], sample["point_id"], group, reference, "", ""))
            sheets.append((label, rows, (42, 47, 9, 20, 20, 34), True))
        sheets.append(("说明", [
            ("样点解译说明", None),
            ("job_id（任务 ID）", self.result["job_id"]),
            ("抽样运行 ID", self.result["run_id"]),
            ("地类编码", "类别名称"),
            *((entry["code"], entry["name"]) for entry in LEGEND),
        ], (28, 115), False))

        workbook = self.root / "legacy_interpretation.xlsx"
        workbook.write_bytes(review._workbook(sheets))
        output = review.read_interpretation(workbook, self.result, self.plan, LEGEND)
        self.assertEqual(output["issues"], [])
        duplicate = [dict(entry, name="同名地类") for entry in LEGEND]
        self.assertEqual(review.read_interpretation(workbook, self.result, self.plan, duplicate), output)
        interpretation = output["interpretation"]
        self.assertEqual(interpretation["labelled"], len(self.required_ids))
        for record in interpretation["records"]:
            if record["point_id"] in expected:
                self.assertEqual(record["reference_code"], expected[record["point_id"]])
            else:
                self.assertIsNone(record["reference_code"])

    def test_literal_xhhhh_text_roundtrips_in_names_and_manual_choices(self):
        legend = [
            {"code": 1, "name": "乔木_x0041_林"},
            {"code": 2, "name": "灌木_x005F_地"},
            {"code": 3, "name": "草地"},
        ]
        names_by_code = {"1": "乔木_x0041_林", "2": "灌木_x005F_地", "3": "草地"}
        parts = _xlsx_parts(self.export(legend=legend)["interpretation.xlsx"])

        legend_root = _root(parts, "图例")
        listed = [_raw_text(cells.get("A")) for _, cells in _rows(legend_root)[1:]]
        self.assertEqual(listed, ["乔木_x005F_x0041_林", "灌木_x005F_x005F_地", "草地"])
        self.assertEqual([_decoded(cells.get("A")) for _, cells in _rows(legend_root)[1:]],
                         ["乔木_x0041_林", "灌木_x005F_地", "草地"])

        expected = {}
        cyclic = ["乔木_x0041_林", "灌木_x005F_地", "草地"]
        codes = {"乔木_x0041_林": 1, "灌木_x005F_地": 2, "草地": 3}
        for label in review.GROUPS.values():
            root = _root(parts, label)
            product_column = _column_for(root, "产品地类")
            reference_column = _column_for(root, "解译地类（下拉选择）")
            for record in _table(root):
                product_code = record["text"]["产品编码"]
                expected_name = names_by_code[product_code]
                self.assertEqual(record["text"]["产品地类"], expected_name)
                if product_code == "1":
                    self.assertEqual(_raw_text(record["cells"][product_column]),
                                     "乔木_x005F_x0041_林")
                if self.plan_by_id[record["text"]["样点 ID"]]["required"]:
                    name = cyclic[len(expected) % len(cyclic)]
                    _set_string(root, record["row"], reference_column, name)
                    expected[record["text"]["样点 ID"]] = codes[name]
            _store_root(parts, label, root)

        workbook = self.root / "literal_interpretation.xlsx"
        workbook.write_bytes(_xlsx_blob(parts))
        output = review.read_interpretation(workbook, self.result, self.plan, legend)
        self.assertEqual(output["issues"], [])
        for record in output["interpretation"]["records"]:
            if record["point_id"] in expected:
                self.assertEqual(record["reference_code"], expected[record["point_id"]])
            else:
                self.assertIsNone(record["reference_code"])
        # The escaped manual choices were decoded exactly to the legend names.
        self.assertIn(1, expected.values())
        self.assertIn(2, expected.values())

    def test_legend_names_must_be_nonempty_and_unique_after_trimming(self):
        duplicate = [{"code": 1, "name": "水体"}, {"code": 2, "name": " 水体 "},
                     {"code": 3, "name": "森林"}]
        with self.assertRaises(ValueError) as raised:
            review.write_package(self.root / "duplicate.zip", self.result, 2018,
                                 duplicate, self.plan)
        self.assertIn("唯一", str(raised.exception))
        self.assertFalse((self.root / "duplicate.zip").exists())

        blank = [{"code": 1, "name": "   "}, {"code": 2, "name": "森林"}]
        with self.assertRaises(ValueError) as raised:
            review.write_package(self.root / "blank.zip", self.result, 2018, blank, self.plan)
        self.assertIn("不能为空", str(raised.exception))
        self.assertFalse((self.root / "blank.zip").exists())


if __name__ == "__main__":
    unittest.main()
