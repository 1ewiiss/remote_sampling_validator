"""Seed 47 worker for model checks, local sampling, interpretation and accuracy reports.

For check_models and sample_local, model_dir is the absolute path to the
extracted Seed47_Model_Handoff directory containing manifest.json.

sample_local uses product_tiff and spectral_tiff paths, an array of integer
legend_codes, a positive budget and a nonnegative integer seed. The spectral
GeoTIFF must match the product grid. Its 24 bands are reflectances in S1–S4
order, each season ordered B2, B3, B4, B8, B11, B12.
"""

import argparse
from contextlib import contextmanager, redirect_stdout
from importlib.metadata import PackageNotFoundError, version
import json
from pathlib import Path
import platform
import runpy
import sys


PROTOCOL_VERSION = 1
SMOKE_TEST = "smoke_test"
CHECK_MODELS = "check_models"
SAMPLE_LOCAL = "sample_local"
EXPORT_REVIEW = "export_review"
IMPORT_REVIEW = "import_review"
GENERATE_ACCURACY = "generate_accuracy"
RESULT_NAME = "result.json"
MODEL_PACKAGES = ("numpy", "scipy", "scikit-learn", "joblib", "torch")
WEIGHT_SUFFIXES = (".joblib", ".pt")


class OperationError(Exception):
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code


class ModelCheckError(OperationError):
    """An error in the frozen model package or its self-check."""


def read_request(path):
    request = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(request, dict):
        raise ValueError("request must be a JSON object")

    version = request.get("protocol_version")
    if type(version) is not int or version != PROTOCOL_VERSION:
        raise ValueError(f"protocol_version must be the integer {PROTOCOL_VERSION}")
    operation = request.get("operation")
    operations = (SMOKE_TEST, CHECK_MODELS, SAMPLE_LOCAL, EXPORT_REVIEW, IMPORT_REVIEW, GENERATE_ACCURACY)
    if operation not in operations:
        raise ValueError(f"operation must be one of {operations}")

    required_paths = ("product_tiff", "spectral_tiff") if operation == SAMPLE_LOCAL else ()
    for field in ("job_id", "run_id", "output_dir", *required_paths):
        value = request.get(field)
        if not isinstance(value, str) or not value.strip() or "\0" in value:
            raise ValueError(f"{field} must be a non-empty string without NUL")
    if operation in (CHECK_MODELS, SAMPLE_LOCAL):
        model_dir = request.get("model_dir")
        if not isinstance(model_dir, str) or "\0" in model_dir or not Path(model_dir).is_absolute():
            raise ValueError("model_dir must be an absolute path to the extracted handoff")
    if operation == SAMPLE_LOCAL:
        legend = request.get("legend_codes")
        if not isinstance(legend, list) or not legend or any(type(code) is not int for code in legend):
            raise ValueError("legend_codes must be a non-empty array of integer product codes")
        budget = request.get("budget")
        if type(budget) is not int or budget <= 0:
            raise ValueError("budget must be a positive integer")
        seed = request.get("seed")
        if type(seed) is not int or not 0 <= seed < 2**64:
            raise ValueError("seed must be an integer in [0, 2**64 - 1]")
    if operation in (EXPORT_REVIEW, IMPORT_REVIEW, GENERATE_ACCURACY):
        for field in ("sample_result", "saved_plan"):
            if not isinstance(request.get(field), dict):
                raise ValueError(f"{field} must be an object")
        if request["sample_result"].get("job_id") != request["job_id"]:
            raise ValueError("sample result belongs to another job")
        if not isinstance(request.get("legend"), list):
            raise ValueError("review needs the sampling legend")
    if operation == EXPORT_REVIEW:
        if type(request.get("year")) is not int or not isinstance(request.get("review_parameters"), dict):
            raise ValueError("review export needs the sampling year and review parameters")
    if operation == IMPORT_REVIEW:
        workbook = request.get("workbook_path")
        if not isinstance(workbook, str) or "\0" in workbook or not Path(workbook).is_absolute():
            raise ValueError("review import needs an absolute Excel workbook path")
        if Path(workbook).suffix.lower() != ".xlsx" or not request["saved_plan"]:
            raise ValueError("review import needs an XLSX workbook and the saved review plan")
    if operation == GENERATE_ACCURACY:
        published = request.get("published_run")
        sampling = published.get("request") if isinstance(published, dict) else None
        if (
            not isinstance(sampling, dict) or published.get("status") != "succeeded"
            or published.get("run_id") != request["sample_result"].get("run_id")
            or sampling.get("job_id") != request["job_id"]
            or sampling.get("legend") != request["legend"]
            or not isinstance(request.get("interpretation"), dict)
            or not isinstance(request.get("workbook_path"), str)
        ):
            raise ValueError("accuracy needs the published run and its validated interpretation")
    return request


def emit_progress(run, stage, status, percent, *, error_code=None):
    event = {**run, "stage": stage, "status": status, "percent": percent}
    if error_code is not None:
        event["error_code"] = error_code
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


def read_model_manifest(model_dir):
    manifest_path = model_dir / "manifest.json"
    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        checkpoint = manifest["seed47_checkpoint"]
        training = (checkpoint["seed"], checkpoint["training_episodes"])
        if manifest["schema_version"] != 1 or training != (47, 30400):
            raise ValueError("expected the Seed 47 manifest for checkpoint 30400")
        expected = manifest["environment"]
        versions = {name: expected["source_packages"][name] for name in MODEL_PACKAGES}
        identity = {
            "b_model_id": manifest["b_model_id"],
            "seed47_checkpoint": {
                "seed": checkpoint["seed"],
                "training_episodes": checkpoint["training_episodes"],
                "sha256": checkpoint["sha256"],
            },
        }
        package_files = (Path(entry["path"]) for entry in manifest["files"])
        weight_paths = [path for path in package_files if path.suffix in WEIGHT_SUFFIXES]
        expected_runtime = {
            "python": expected["python"],
            "platform": expected["platform"],
            "architecture": expected["architecture"],
            "packages": versions,
        }
    except (OSError, ValueError, KeyError, TypeError) as error:
        raise ModelCheckError("model_package_error", f"{manifest_path}: {error}") from error

    for relative_path in weight_paths:
        weight = model_dir / relative_path
        if not weight.is_file():
            raise ModelCheckError("missing_weights", f"missing model weight: {weight}")

    return identity, expected_runtime


def check_model_environment(expected):
    try:
        packages = {name: version(name) for name in MODEL_PACKAGES}
    except PackageNotFoundError as error:
        raise ModelCheckError(
            "dependency_error", f"missing Python package: {error.name}"
        ) from error

    runtime = {
        "python": platform.python_version(),
        "platform": platform.system(),
        "architecture": platform.machine(),
    }
    for name, actual in (*runtime.items(), *packages.items()):
        required = expected[name] if name in runtime else expected["packages"][name]
        if actual != required:
            raise ModelCheckError(
                "dependency_error", f"{name}: expected {required}, found {actual}"
            )
    return {**runtime, "packages": packages}


@contextmanager
def open_frozen_models(model_dir):
    identity, expected_runtime = read_model_manifest(model_dir)
    entry_path = model_dir / "model_inference.py"
    if not entry_path.is_file():
        raise ModelCheckError("model_package_error", f"missing model entry point: {entry_path}")
    runtime = check_model_environment(expected_runtime)

    # Use the package's own entry point and keep its diagnostic prints off stdout.
    sys.path.insert(0, str(model_dir))
    try:
        with redirect_stdout(sys.stderr):
            inference = runpy.run_path(str(entry_path))
            metadata_path = inference["B_DIRECTORY"] / "metadata.json"
            b_metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
            if b_metadata["model_id"] != identity["b_model_id"]:
                raise ValueError("B model ID does not match the handoff manifest")
            if inference["CHECKPOINT_SHA256"] != identity["seed47_checkpoint"]["sha256"]:
                raise ValueError("Seed 47 checkpoint SHA-256 does not match the handoff manifest")
            yield inference, {"models": identity, "environment": runtime}
    finally:
        sys.path.remove(str(model_dir))


def check_frozen_models(model_dir):
    try:
        with open_frozen_models(model_dir) as (inference, metadata):
            inference["self_check"]()
    except ModelCheckError:
        raise
    except Exception as error:
        raise ModelCheckError(operation_error_code(error, CHECK_MODELS), str(error)) from error
    return metadata


def sample_local(request):
    if __package__:
        from .grid import read_evaluation_grid
        from . import sampling
    else:
        from grid import read_evaluation_grid
        import sampling

    try:
        grid = read_evaluation_grid(request["product_tiff"], request["legend_codes"])
        spectral = sampling.read_spectral_cube(request["spectral_tiff"], grid)
    except (OSError, ValueError) as error:
        raise OperationError("invalid_input", str(error)) from error

    budget, seed = request["budget"], request["seed"]
    with open_frozen_models(Path(request["model_dir"])) as (inference, metadata):
        max_budget = min(grid.product.size, max(inference["TRAINING_BUDGETS"]))
        if budget > max_budget:
            raise OperationError("invalid_budget", f"budget must not exceed {max_budget}")

        from risk_b.features import spatial_features

        risk = sampling.predict_risks(
            grid, spectral, inference["load_b_model"](), inference["predict_b"], spatial_features
        )
        result = sampling.draw_samples(
            grid, risk, budget=budget, seed=seed, job_id=request["job_id"],
            policy=inference["load_policy"](), sample_points=inference["sample_points"],
        )

    return {
        **metadata,
        **result,
        "grid": grid.metadata(),
        "budget": budget,
        "seed": seed,
        "risk_summary": {"min": float(risk.min()), "max": float(risk.max())},
    }


def operation_error_code(error, operation):
    if isinstance(error, OperationError):
        return error.code
    if isinstance(error, ImportError) or getattr(error, "winerror", None) in (126, 127, 193, 1114):
        return "dependency_error"
    if operation == EXPORT_REVIEW:
        return "review_export_failed"
    if operation == IMPORT_REVIEW:
        return "review_import_failed"
    if operation == GENERATE_ACCURACY:
        return "accuracy_failed"
    if isinstance(error, FileNotFoundError) and error.filename:
        if Path(error.filename).suffix in WEIGHT_SUFFIXES:
            return "missing_weights"
    return "model_check_failed" if operation == CHECK_MODELS else "sample_local_failed"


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
    operation = request["operation"]
    if operation == SMOKE_TEST:
        result = smoke_test_result(run)
    else:
        emit_progress(run, operation, "running", 25)
        try:
            if operation == CHECK_MODELS:
                operation_result = check_frozen_models(Path(request["model_dir"]))
            elif operation == GENERATE_ACCURACY:
                if __package__:
                    from . import accuracy
                else:
                    import accuracy

                stats = accuracy.estimate(request["sample_result"], request["saved_plan"],
                                          request["interpretation"], request["legend"])
                operation_result = {"accuracy": stats, "sample_run_id": request["sample_result"]["run_id"]}
            elif operation in (EXPORT_REVIEW, IMPORT_REVIEW):
                if __package__:
                    from . import review
                else:
                    import review

                if operation == EXPORT_REVIEW:
                    plan = review.make_plan(request["sample_result"], request["review_parameters"], request["saved_plan"])
                    operation_result = {"review_plan": plan, "package": review.PACKAGE_NAME}
                else:
                    operation_result = review.read_interpretation(Path(request["workbook_path"]),
                        request["sample_result"], request["saved_plan"], request["legend"])
            else:
                operation_result = sample_local(request)
            result = {**run, **operation_result}
        except Exception as error:
            error_code = operation_error_code(error, operation)
            print(f"{operation} [{error_code}]: {error}", file=sys.stderr)
            emit_progress(run, operation, "failed", 25, error_code=error_code)
            return 1

    emit_progress(run, "write_result", "running", 50)
    try:
        result_json = json.dumps(result, indent=2, allow_nan=False) + "\n"
        output_dir = Path(request["output_dir"])
        # Claim this run's directory before writing any files.
        output_dir.mkdir(parents=True)
        if operation == EXPORT_REVIEW:
            review.write_package(output_dir / review.PACKAGE_NAME, request["sample_result"],
                                 request["year"], request["legend"], result["review_plan"])
        if operation == GENERATE_ACCURACY:
            accuracy.write_reports(output_dir, request["sample_result"], request["saved_plan"],
                                   request["legend"], request["published_run"], request["workbook_path"],
                                   result["accuracy"])
        pending = output_dir / f"{RESULT_NAME}.tmp"
        pending.write_text(result_json, encoding="utf-8")
        pending.replace(output_dir / RESULT_NAME)
    except (OSError, ValueError, KeyError, TypeError) as error:
        print(f"write_result: {error}", file=sys.stderr)
        emit_progress(run, "write_result", "failed", 50)
        return 1

    emit_progress(run, "write_result", "succeeded", 100)
    return 0


if __name__ == "__main__":
    sys.dont_write_bytecode = True
    sys.stderr.reconfigure(encoding="utf-8", errors="backslashreplace")
    raise SystemExit(main())
