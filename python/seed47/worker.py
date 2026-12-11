"""Seed 47 process entry point with a deterministic offline smoke test."""

import argparse
import json
from pathlib import Path
import sys


PROTOCOL_VERSION = 1
OPERATION = "smoke_test"
RESULT_NAME = "result.json"


def read_request(path):
    request = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(request, dict):
        raise ValueError("request must be a JSON object")

    version = request.get("protocol_version")
    if type(version) is not int or version != PROTOCOL_VERSION:
        raise ValueError(f"protocol_version must be the integer {PROTOCOL_VERSION}")
    if request.get("operation") != OPERATION:
        raise ValueError(f"operation must be {OPERATION!r}")

    for field in ("job_id", "run_id", "output_dir"):
        value = request.get(field)
        if not isinstance(value, str) or not value.strip() or "\0" in value:
            raise ValueError(f"{field} must be a non-empty string without NUL")
    return request


def emit_progress(run, stage, status, percent):
    event = {**run, "stage": stage, "status": status, "percent": percent}
    print(json.dumps(event), flush=True)


def smoke_test_result(run):
    rows = [
        (0, 0, 0, 0.04, 0),
        (0, 3, 0, 0.18, 0),
        (2, 1, 2, 0.73, 1),
    ]
    points = [
        {
            "point_id": f"{run['job_id']}-P{rank:04d}",
            "row": row,
            "col": col,
            "product_code": product_code,
            "risk": risk,
            "layer": layer,
        }
        for rank, (row, col, product_code, risk, layer) in enumerate(rows, 1)
    ]
    return {
        **run,
        "points": points,
        "layers": [
            {"layer": 0, "N_h": 60, "n_h": 2},
            {"layer": 1, "N_h": 40, "n_h": 1},
        ],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--request", type=Path, required=True)
    args = parser.parse_args()

    try:
        request = read_request(args.request)
    except (ValueError, OSError) as error:
        print(f"request: {error}", file=sys.stderr)
        return 2

    run = {field: request[field] for field in ("protocol_version", "job_id", "run_id")}
    emit_progress(run, "prepare", "running", 0)
    result = smoke_test_result(run)

    emit_progress(run, "write_result", "running", 50)
    try:
        output_dir = Path(request["output_dir"])
        # Claim this run's directory before writing any files.
        output_dir.mkdir(parents=True)
        pending = output_dir / f"{RESULT_NAME}.tmp"
        pending.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
        pending.replace(output_dir / RESULT_NAME)
    except OSError as error:
        print(f"write_result: {error}", file=sys.stderr)
        emit_progress(run, "write_result", "failed", 50)
        return 1

    emit_progress(run, "write_result", "succeeded", 100)
    return 0


if __name__ == "__main__":
    sys.stderr.reconfigure(encoding="utf-8", errors="backslashreplace")
    raise SystemExit(main())
