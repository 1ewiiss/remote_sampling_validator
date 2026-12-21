"""Seed 47 accuracy-report fixtures."""

import unittest

from python.seed47 import accuracy


class AccuracyReportTests(unittest.TestCase):
    def test_gee_published_run_has_no_local_spectral_path(self):
        result = {
            "job_id": "JOB-1",
            "run_id": "RUN-1",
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
        }
        plan = {
            "parameters": {
                "t_low": 0.1,
                "t_review": 0.5,
                "review_mode": "full",
            },
            "audit_seed": "a" * 64,
            "cells": [],
        }
        stats = {
            "mode": "full",
            "sampled": 1,
            "labelled": 1,
            "required": 1,
            "used": 1,
            "population": 1,
            "layers": [{"layer": 0, "N_h": 1, "n_h": 1, "used": 1}],
            "matrix": [[1.0]],
            "row_totals": [1.0],
            "column_totals": [1.0],
            "matrix_total": 1.0,
            "oa": 1.0,
            "ua": [1.0],
            "pa": [1.0],
        }
        published_run = {
            "request": {
                "operation": "sample_gee",
                "year": 2018,
                "product_tiff": "product.tif",
                "gee_project": "demo",
            },
            "input_fingerprints": {},
        }

        tables = accuracy._report_tables(
            result,
            plan,
            [{"code": 1, "name": "水"}],
            published_run,
            "/tmp/review.xlsx",
            stats,
        )

        metadata = dict(tables["任务与统计说明"])
        self.assertEqual(metadata["24 波段光谱影像"], accuracy.NA)
        self.assertFalse(any("种子" in key for key in metadata))
        self.assertNotIn("Seed 47", accuracy._html_report(tables))
        self.assertNotIn("Seed 47", str(tables))


if __name__ == "__main__":
    unittest.main()
