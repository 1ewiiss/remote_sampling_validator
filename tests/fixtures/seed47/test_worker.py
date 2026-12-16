"""Seed 47 worker fixtures for request validation, reports and failure progress."""

from contextlib import nullcontext, redirect_stderr, redirect_stdout
from io import StringIO
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest import mock

import numpy as np

from python.seed47 import gee, grid, sampling, worker


def accuracy_request(output_dir: Path, *, input_fingerprints):
    legend = [{"code": 1, "name": "water"}]
    sample_result = {
        "protocol_version": 1,
        "job_id": "job-1",
        "run_id": "run-1",
        "budget": 1,
        "seed": 47,
        "grid": {
            "crs": "EPSG:32647",
            "transform": [10, 0, 500000, 0, -10, 4100000],
            "width": 1,
            "height": 1,
            "bounds": [500000, 4099990, 500010, 4100000],
            "valid_pixel_count": 1,
        },
        "models": {
            "b_model_id": "b" * 64,
            "seed47_checkpoint": {
                "seed": 47,
                "training_episodes": 30400,
                "sha256": "c" * 64,
            },
        },
        "points": [
            {
                "point_id": "job-1-P0001",
                "rank": 1,
                "layer": 0,
                "product_code": 1,
                "row": 0,
                "col": 0,
                "risk": 0.05,
                "pixel_index": 0,
            }
        ],
        "layers": [{"layer": 0, "N_h": 1, "n_h": 1}],
    }
    plan = {
        "version": 1,
        "sample_run_id": "run-1",
        "parameters": {"t_low": 0.1, "t_review": 0.5, "review_mode": "full"},
        "audit_seed": "a" * 64,
        "points": [
            {"point_id": "job-1-P0001", "longitude": 100.0, "latitude": 0.0,
             "review_group": "low", "required": True}
        ],
        "cells": [
            {"layer": 0, "review_group": "low", "m": 1, "k": 1,
             "required_point_ids": ["job-1-P0001"]}
        ],
    }
    interpretation = {
        "version": 1,
        "sample_run_id": "run-1",
        "records": [
            {"point_id": "job-1-P0001", "reference_code": 1,
             "image_date": "", "notes": ""}
        ],
        "labelled": 1,
        "mode": "full",
    }
    published_run = {
        "status": "succeeded",
        "run_id": "run-1",
        "request": {
            "protocol_version": 1,
            "operation": "sample_local",
            "job_id": "job-1",
            "product_tiff": "product.tif",
            "spectral_tiff": "spectral.tif",
            "legend": legend,
            "legend_codes": [1],
            "budget": 1,
            "seed": 47,
        },
        "input_fingerprints": input_fingerprints,
    }
    return {
        "protocol_version": 1,
        "operation": "generate_accuracy",
        "job_id": "job-1",
        "run_id": "report-1",
        "output_dir": str(output_dir),
        "sample_result": sample_result,
        "saved_plan": plan,
        "legend": legend,
        "interpretation": interpretation,
        "published_run": published_run,
        "workbook_path": "review.xlsx",
    }


def run_worker(request: dict, root: Path):
    request_path = root / "request.json"
    request_path.write_text(json.dumps(request), encoding="utf-8")
    stdout = StringIO()
    stderr = StringIO()
    with mock.patch.object(worker.sys, "argv", ["worker.py", "--request", str(request_path)]):
        with redirect_stdout(stdout), redirect_stderr(stderr):
            code = worker.main()
    events = [json.loads(line) for line in stdout.getvalue().splitlines() if line]
    return code, events, stderr.getvalue()


class WorkerSamplingTests(unittest.TestCase):
    def test_impossible_budget_fails_before_spectral_reads_or_model_loading(self):
        product = SimpleNamespace(product=np.array([1, 2, 2]))
        for operation in (worker.SAMPLE_LOCAL, worker.SAMPLE_GEE):
            for budget in (1, 4):
                with self.subTest(operation=operation, budget=budget), TemporaryDirectory() as directory:
                    root = Path(directory)
                    output = root / "output"
                    request = {
                        "protocol_version": 1, "operation": operation, "job_id": "job",
                        "run_id": "run", "output_dir": str(output), "model_dir": str(root),
                        "product_tiff": str(root / "product.tif"),
                        "spectral_tiff": str(root / "spectral.tif"), "gee_project": "example",
                        "year": 2018, "legend_codes": [1, 2, 3], "seed": 47, "budget": budget,
                    }
                    with mock.patch.object(grid, "read_evaluation_grid", return_value=product), \
                         mock.patch.object(sampling, "open_spectral_raster") as open_spectral, \
                         mock.patch.object(gee, "fetch_spectral_cube") as fetch_spectral, \
                         mock.patch.object(worker, "open_frozen_models") as open_models:
                        code, events, stderr = run_worker(request, root)
                    self.assertEqual(code, 1, stderr)
                    self.assertEqual(events[-1]["status"], "failed")
                    self.assertEqual(events[-1]["error_code"], "invalid_budget")
                    self.assertFalse(output.exists())
                    open_spectral.assert_not_called()
                    fetch_spectral.assert_not_called()
                    open_models.assert_not_called()


    def test_budget_above_model_cap_fails_before_gee_download(self):
        with TemporaryDirectory() as directory:
            root = Path(directory)
            output = root / "output"
            request = {
                "protocol_version": 1, "operation": worker.SAMPLE_GEE, "job_id": "job",
                "run_id": "run", "output_dir": str(output), "model_dir": str(root),
                "product_tiff": str(root / "product.tif"), "gee_project": "example",
                "year": 2018, "legend_codes": [1], "seed": 47, "budget": 801,
            }
            product = SimpleNamespace(product=np.ones(1000, dtype=np.int32))
            inference = {"TRAINING_BUDGETS": (50, 100, 200, 400, 800)}
            with (
                mock.patch.object(grid, "read_evaluation_grid", return_value=product),
                mock.patch.object(sampling, "_validate_spatial_grid"),
                mock.patch.object(gee, "fetch_spectral_cube") as fetch_spectral,
                mock.patch.object(worker, "open_frozen_models", return_value=nullcontext((inference, {}))),
            ):
                code, events, stderr = run_worker(request, root)

            self.assertEqual(code, 1, stderr)
            self.assertEqual(events[-1]["error_code"], "invalid_budget")
            self.assertIn("800", stderr)
            fetch_spectral.assert_not_called()
            self.assertFalse(output.exists())


class WorkerReportTests(unittest.TestCase):
    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)

    def test_report_does_not_require_year_or_legends_in_sampling_request(self):
        request = accuracy_request(self.root / "output", input_fingerprints={})
        request["published_run"]["request"].pop("year", None)
        request["published_run"]["request"].pop("legend", None)

        code, events, stderr = run_worker(request, self.root)

        self.assertEqual(code, 0, stderr)
        self.assertEqual(events[-1]["stage"], "write_result")
        self.assertEqual(events[-1]["status"], "succeeded")
        self.assertTrue((self.root / "output" / "result.json").is_file())
        self.assertTrue((self.root / "output" / "accuracy.html").is_file())
        self.assertTrue((self.root / "output" / "accuracy.xlsx").is_file())

    def test_write_result_failure_emits_failed_progress(self):
        request = accuracy_request(self.root / "output", input_fingerprints=[])

        code, events, stderr = run_worker(request, self.root)

        self.assertEqual(code, 1)
        self.assertIn("write_result:", stderr)
        failed = [event for event in events if event["stage"] == "write_result"
                  and event["status"] == "failed"]
        self.assertEqual(len(failed), 1)
        self.assertFalse((self.root / "output" / "result.json").exists())


if __name__ == "__main__":
    unittest.main()
