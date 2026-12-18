"""Estimate area-adjusted accuracy from a published sample and its saved reviews."""

from collections import Counter, defaultdict
from html import escape
from math import fsum, isclose
from pathlib import Path


REPORT_TITLE = "土地覆盖精度报告"
HTML_NAME = "accuracy.html"
EXCEL_NAME = "accuracy.xlsx"
NA = "不适用"
GROUP_NAMES = {"low": "低风险", "medium": "中风险", "high": "高风险"}
MODE_NAMES = {"full": "全量核验", "random": "分层随机核验"}


def _index(rows, key):
    indexed = {}
    for row in rows:
        value = row[key]
        if value in indexed:
            raise ValueError(f"已保存的 {key} 重复：{value}")
        indexed[value] = row
    return indexed


def estimate(result, plan, interpretation, legend):
    """Return the matrix and accuracy metrics, with null for undefined ratios."""
    run_id = result["run_id"]
    if (
        not run_id
        or plan["sample_run_id"] != run_id
        or interpretation["sample_run_id"] != run_id
    ):
        raise ValueError("核验计划或回填与已发布抽样不一致。")

    classes = _index(legend, "code")
    layers = _index(result["layers"], "layer")
    points = _index(result["points"], "point_id")
    review_points = _index(plan["points"], "point_id")
    records = _index(interpretation["records"], "point_id")
    if not points or points.keys() != review_points.keys() or points.keys() != records.keys():
        raise ValueError("核验点号或回填点号与已发布抽样不一致。")
    if any(type(code) is not int for code in classes):
        raise ValueError("图例的类别编码须为整数。")

    population = result["grid"]["valid_pixel_count"]
    sampled = Counter(point["layer"] for point in points.values())
    if any(
        type(row["N_h"]) is not int or type(row["n_h"]) is not int
        or not 0 < row["n_h"] <= row["N_h"] or row["n_h"] != sampled[layer]
        for layer, row in layers.items()
    ) or sampled.keys() != layers.keys() or not (
        type(population) is int and population > 0
        and sum(row["N_h"] for row in layers.values()) == population
    ):
        raise ValueError("原抽样层点数或有效域像元总数不一致。")

    cells = defaultdict(set)
    required = defaultdict(set)
    references = {}
    for point_id, point in points.items():
        review = review_points[point_id]
        group = review["review_group"]
        reference = records[point_id]["reference_code"]
        product = point["product_code"]
        if type(product) is not int or product not in classes:
            raise ValueError(f"点 {point_id} 的产品类不在已保存的图例中。")
        if group not in GROUP_NAMES or type(review["required"]) is not bool:
            raise ValueError(f"点 {point_id} 的核验组或必填标记无效。")
        cell = point["layer"], group
        cells[cell].add(point_id)
        if review["required"]:
            required[cell].add(point_id)
            if reference is None:
                raise ValueError(f"必填点 {point_id} 缺少参考类。")
        if reference is not None:
            if type(reference) is not int or reference not in classes:
                raise ValueError(f"点 {point_id} 的参考类不在已保存的图例中。")
            references[point_id] = reference

    factors = {}
    for row in plan["cells"]:
        cell = row["layer"], row["review_group"]
        m, k = row["m"], row["k"]
        ids = row["required_point_ids"]
        if (
            cell in factors or cell not in cells or type(m) is not int or type(k) is not int
            or not 0 < k <= m or m != len(cells[cell])
            or k != len(ids) or k != len(required[cell]) or set(ids) != required[cell]
        ):
            raise ValueError(f"原抽样层 {cell[0]}、解译组 {cell[1]} 的核验点数或名单不一致。")
        factors[cell] = m / k
    if factors.keys() != cells.keys():
        raise ValueError("已保存的核验计划缺少交叉单元。")

    labelled = len(references)
    mode = "full" if labelled == len(points) else "random"
    if interpretation["mode"] != mode or interpretation["labelled"] != labelled:
        raise ValueError("已保存的回填点数或统计口径无效。")

    contributions = defaultdict(list)
    used_by_layer = Counter()
    for point_id, point in points.items():
        review = review_points[point_id]
        if mode == "random" and not review["required"]:
            continue
        layer = point["layer"]
        weight = layers[layer]["N_h"] / layers[layer]["n_h"]
        if mode == "random":
            weight *= factors[layer, review["review_group"]]
        contributions[point["product_code"], references[point_id]].append(weight / population)
        used_by_layer[layer] += 1

    codes = list(classes)
    matrix = [[fsum(contributions.get((product, reference), ())) for reference in codes] for product in codes]
    rows = [fsum(row) for row in matrix]
    columns = [fsum(column) for column in zip(*matrix)]
    total = fsum(rows)
    if not isclose(total, 1.0, rel_tol=0.0, abs_tol=1e-12):
        raise ValueError(f"面积比例矩阵合计应为 1，实际为 {total:.16g}。")

    diagonal = [matrix[i][i] for i in range(len(codes))]
    return {
        "mode": mode,
        "sampled": len(points),
        "labelled": labelled,
        "required": sum(len(ids) for ids in required.values()),
        "used": sum(used_by_layer.values()),
        "population": population,
        "layers": [{**row, "used": used_by_layer[layer]} for layer, row in layers.items()],
        "matrix": matrix,
        "row_totals": rows,
        "column_totals": columns,
        "matrix_total": total,
        "oa": fsum(diagonal),
        "ua": [value / marginal if marginal else None for value, marginal in zip(diagonal, rows)],
        "pa": [value / marginal if marginal else None for value, marginal in zip(diagonal, columns)],
    }


def _report_tables(result, plan, legend, published_run, workbook_path, stats):
    request = published_run["request"]
    grid = result["grid"]
    models = result["models"]
    checkpoint = models["seed47_checkpoint"]
    settings = plan["parameters"]
    ratios = settings.get("review_ratios", {})
    overview = [
        ("项目", "值"),
        ("总体精度 OA", stats["oa"]),
        ("面积比例矩阵合计", stats["matrix_total"]),
        ("有效域像元数 N", stats["population"]),
        ("实际抽样点数", stats["sampled"]),
        ("计划必填点数", stats["required"]),
        ("已回填点数", stats["labelled"]),
        ("纳入统计的实际核验点数", stats["used"]),
        ("统计口径", MODE_NAMES[stats["mode"]]),
    ]
    metadata = [
        ("项目", "值"),
        ("任务 ID", result["job_id"]),
        ("抽样运行 ID", result["run_id"]),
        ("产品年份", request.get("year", NA)),
        ("土地覆盖分类图", request["product_tiff"]),
        ("24 波段光谱影像", request.get("spectral_tiff") or NA),
        ("Google Earth Engine 项目 ID", request.get("gee_project", "") or NA),
        ("评估网格 CRS", grid["crs"]),
        ("仿射变换", ", ".join(map(str, grid["transform"]))),
        ("网格宽度（像元）", grid["width"]),
        ("网格高度（像元）", grid["height"]),
        ("评估范围（xmin, ymin, xmax, ymax）", ", ".join(map(str, grid["bounds"]))),
        ("评估方法", "Seed 47 使用冻结的 B 模型估计误分类风险，采用 PPO 策略抽样，按面积加权计算精度。"),
        ("B 模型标识", models["b_model_id"]),
        ("PPO 模型种子", checkpoint["seed"]),
        ("PPO 训练回合", checkpoint["training_episodes"]),
        ("PPO 权重 SHA-256", checkpoint["sha256"]),
        ("目标样点数", result["budget"]),
        ("抽样种子", result["seed"]),
        ("低风险上限", settings["t_low"]),
        ("中风险上限", settings["t_review"]),
        ("核验方式", MODE_NAMES[settings["review_mode"]]),
        ("核验种子", plan["audit_seed"]),
        ("低风险核验比例", ratios.get("low", NA)),
        ("中风险核验比例", ratios.get("medium", NA)),
        ("参考标签来源", "工程中通过校验的人工解译 Excel 回填"),
        ("回填工作簿", workbook_path or NA),
        ("点权重", "Nₕ / nₕ" if stats["mode"] == "full" else "(Nₕ / nₕ) × (mₕg / kₕg)"),
        ("面积比例", "点权重除以 N，累加到产品类（行）与参考类（列）的交叉位置。"),
        ("精度指标", "OA 为对角线合计，UA 的分母为行合计，PA 的分母为列合计。"),
    ]
    metrics = [("编码", "类别", "用户精度 UA", "生产者精度 PA")]
    metrics += [
        (entry["code"], entry["name"], ua, pa)
        for entry, ua, pa in zip(legend, stats["ua"], stats["pa"])
    ]
    layers = [("原抽样层", "层像元数 Nₕ", "层样点数 nₕ", "纳入统计的点数")]
    layers += [(row["layer"], row["N_h"], row["n_h"], row["used"]) for row in stats["layers"]]
    cells = [("原抽样层", "解译组", "单元样点数 mₕg", "单元必填点数 kₕg")]
    cells += [(row["layer"], GROUP_NAMES[row["review_group"]], row["m"], row["k"]) for row in plan["cells"]]
    inputs = [("已发布抽样的输入文件", "SHA-256")]
    inputs += [(path, digest) for path, digest in published_run["input_fingerprints"].items() if digest]

    matrices = []
    codes = [entry["code"] for entry in legend]
    # Split wide legends to fit the worksheet writer's 16-column limit.
    for start in range(0, len(codes), 14):
        end = start + 14
        rows = [("产品类 \\ 参考类", *codes[start:end], "行合计")]
        rows += [
            (code, *row[start:end], total)
            for code, row, total in zip(codes, stats["matrix"], stats["row_totals"])
        ]
        rows.append(("列合计", *stats["column_totals"][start:end], stats["matrix_total"]))
        name = "面积比例矩阵" if len(codes) <= 14 else f"面积比例矩阵 {len(matrices) + 1}"
        matrices.append((name, rows))
    return {
        "精度概览": overview, "各类精度": metrics, **dict(matrices), "任务与统计说明": metadata,
        "原抽样层": layers, "核验单元": cells, "输入指纹": inputs,
    }


def _html_report(tables):
    sections = [
        '<!DOCTYPE html><html lang="zh-CN"><head><meta charset="utf-8">',
        f'<title>{REPORT_TITLE}</title>',
        '<style>body{font-family:sans-serif;margin:24px;color:#172e3e}',
        'table{border-collapse:collapse;margin:0 0 24px}',
        'th,td{border:1px solid #adbcc6;padding:5px 10px;text-align:left;overflow-wrap:anywhere}',
        'th{background:#eaf2f7}</style></head><body>',
        f'<h1>{REPORT_TITLE}</h1>',
    ]
    for name, rows in tables.items():
        sections.append(f'<h2>{escape(name)}</h2><table border="1" cellspacing="0" cellpadding="5">')
        for index, row in enumerate(rows):
            tag = "th" if index == 0 else "td"
            cells = []
            for column, value in enumerate(row):
                percentage = type(value) is float and (
                    name == "各类精度" or name.startswith("面积比例矩阵")
                    or (column == 1 and row[0] in {"总体精度 OA", "面积比例矩阵合计"})
                )
                text = f"{value:.8%}" if percentage else str(NA if value is None else value)
                cells.append(f"<{tag}>{escape(text)}</{tag}>")
            sections.append("<tr>" + "".join(cells) + "</tr>")
        sections.append("</table>")
    sections.append("</body></html>")
    return "\n".join(sections)


def write_reports(directory: Path, result, plan, legend, published_run, workbook_path, stats):
    if __package__:
        from .review import _workbook
    else:
        from review import _workbook

    tables = _report_tables(result, plan, legend, published_run, workbook_path, stats)
    (directory / HTML_NAME).write_text(_html_report(tables), encoding="utf-8")
    sheets = []
    for name, rows in tables.items():
        widths = {
            "精度概览": (39, 42),
            "任务与统计说明": (39, 105),
            "各类精度": (14, 32, 24, 24),
            "输入指纹": (105, 70),
        }.get(name, (24,) * len(rows[0]))
        values = [[NA if value is None else value for value in row] for row in rows]
        if name == "精度概览":
            values.insert(0, [REPORT_TITLE, None])
            values.append(["Excel 中的精度指标和面积比例", "以 0–1 数值保存，1 表示 100%。"])
        sheets.append((name, values, widths, False))
    (directory / EXCEL_NAME).write_bytes(_workbook(sheets))
