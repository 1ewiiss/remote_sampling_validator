"""Run Seed 47 on a product grid and a locally aligned spectral GeoTIFF."""

from contextlib import contextmanager
from pathlib import Path
from threading import Lock
from xml.etree import ElementTree

import numpy as np
import rasterio
from rasterio.io import MemoryFile
from rasterio.shutil import copy as copy_raster


SPECTRAL_BAND_COUNT = 24
SPATIAL_FEATURE_COUNT = 3
RISK_BATCH_SIZE = 65536

# The handoff samples with a fork of PyTorch's process-wide RNG.
_PPO_LOCK = Lock()


@contextmanager
def open_spectral_raster(path: str | Path, grid):
    """Open a spectral raster and check its bands and geometry without reading pixels."""
    with rasterio.open(path) as dataset:
        if dataset.driver != "GTiff" or dataset.count != SPECTRAL_BAND_COUNT:
            raise ValueError(f"{path}: expected a 24-band spectral GeoTIFF")
        spec = grid.spec
        if (
            dataset.crs != spec.crs
            or dataset.shape != spec.shape
            or dataset.transform != spec.transform
        ):
            raise ValueError(
                f"{path}: spectral CRS, dimensions and affine transform must match "
                "the evaluation grid"
            )
        if any(np.dtype(dtype).kind not in "iuf" for dtype in dataset.dtypes):
            raise ValueError(f"{path}: spectral bands must contain real numeric values")
        yield dataset


def read_spectral_cube(path: str | Path, grid) -> np.ndarray:
    """Read (24, height, width) in S1–S4 order, with B2/B3/B4/B8/B11/B12 per season."""
    with open_spectral_raster(path, grid) as dataset:
        cube = np.empty((SPECTRAL_BAND_COUNT, *grid.spec.shape), dtype=np.float32)
        for band_index, nodata in zip(dataset.indexes, _exact_nodatavals(dataset)):
            band = dataset.read(band_index, masked=True)
            values = band.astype(np.float32, copy=False).filled(np.nan)
            # An explicit band mask can take precedence over the NoData mask.
            if nodata is not None and np.isfinite(nodata):
                values[band.data == nodata] = np.nan
            cube[band_index - 1] = values
    return cube


def _exact_nodatavals(dataset):
    """Return per-band NoData, preserving 64-bit integers from GDAL's VRT."""
    fallback = list(dataset.nodatavals)
    dtypes = [np.dtype(dtype) for dtype in dataset.dtypes]
    if not any(dtype.name in ("int64", "uint64") for dtype in dtypes):
        return fallback
    with MemoryFile(ext=".vrt") as vrt:
        copy_raster(dataset, vrt.name, driver="VRT")
        root = ElementTree.fromstring(vrt.read())
    for index, (band, dtype) in enumerate(zip(root.findall("VRTRasterBand"), dtypes)):
        if index >= len(fallback) or dtype.name not in ("int64", "uint64"):
            continue
        text = band.findtext("NoDataValue")
        if text is not None:
            try:
                fallback[index] = int(text)
            except ValueError:
                pass
    return fallback


def _validate_spatial_grid(grid) -> None:
    """Check the geometry needed for metre-based distances and patch areas."""
    crs, transform = grid.spec.crs, grid.spec.transform
    if not crs.is_projected or crs.linear_units_factor[1] != 1.0:
        raise ValueError("B spatial features require a projected grid in metres")
    a, b, _, d, e, _ = transform[:6]
    cosine = (a * b + d * e) / (np.hypot(a, d) * np.hypot(b, e))
    if not np.isclose(cosine, 0, atol=1e-10):
        raise ValueError("B spatial features require perpendicular pixel axes")


def predict_risks(grid, spectral, model, predict_b, spatial_features, *, batch_size=RISK_BATCH_SIZE):
    """Use the original B functions to predict in evaluation-grid pixel order."""
    _validate_spatial_grid(grid)
    if spectral.shape != (SPECTRAL_BAND_COUNT, *grid.spec.shape):
        raise ValueError("spectral cube must have shape (24, height, width)")
    if batch_size <= 0:
        raise ValueError("risk batch size must be positive")

    # Spatial features only compare class membership. Compact labels keep
    # original negative or wide codes away from the handoff's -1 mask sentinel.
    labels = np.unique(grid.product, return_inverse=True)[1]
    spatial = spatial_features(
        labels, grid.rows, grid.cols, grid.spec.shape,
        grid.spec.transform[:6], model.feature_config,
    )
    size = grid.product.size
    if spatial.shape != (size, SPATIAL_FEATURE_COUNT) or not np.isfinite(spatial).all():
        raise ValueError("B spatial features must be finite and have shape (N, 3)")

    risk = np.empty(size, dtype=np.float32)
    for start in range(0, size, batch_size):
        section = slice(start, min(start + batch_size, size))
        spectra = spectral[:, grid.rows[section], grid.cols[section]].T
        features = np.concatenate((spectra, spatial[section]), axis=1, dtype=np.float32)
        values = predict_b(features, model)
        if values.shape != risk[section].shape:
            raise ValueError("B must return one risk value per input pixel")
        if not np.isfinite(values).all() or np.any((values < 0) | (values > 1)):
            raise ValueError("B risk values must be finite and lie in [0, 1]")
        risk[section] = values
    return risk


def draw_samples(grid, risk, *, budget, seed, job_id, policy, sample_points) -> dict:
    """Call the frozen policy and build point records and original-layer counts."""
    population = {
        "product": grid.product,
        "risk": risk,
        "rows": grid.rows,
        "cols": grid.cols,
        "shape": grid.spec.shape,
    }
    with _PPO_LOCK:
        selected, counts = sample_points(population, budget, seed, policy)

    pixels = np.array([point["pixel_index"] for point in selected], dtype=np.intp)
    layers = np.array([point["layer"] for point in selected], dtype=np.intp)
    if pixels.size != budget or np.unique(pixels).size != budget:
        raise ValueError("PPO must return the requested number of unique pixels")
    if np.any((pixels < 0) | (pixels >= grid.product.size)):
        raise ValueError("PPO returned an index outside the valid population")
    if (
        counts.ndim != 1
        or np.any(counts <= 0)
        or counts.sum() != grid.product.size
        or np.any((layers < 0) | (layers >= counts.size))
    ):
        raise ValueError("PPO returned inconsistent original-layer totals or assignments")
    sampled = np.bincount(layers, minlength=counts.size)
    if np.any((sampled == 0) | (sampled > counts)):
        raise ValueError("PPO must cover every nonempty layer within its population size")

    points = [
        {
            "point_id": f"{job_id}-P{rank:04d}",
            "rank": rank,
            "pixel_index": int(pixel),
            "row": int(grid.rows[pixel]),
            "col": int(grid.cols[pixel]),
            "product_code": int(grid.product[pixel]),
            "risk": float(risk[pixel]),
            "layer": int(layer),
            "risk_group": int(selection["risk_group"]),
        }
        for rank, (pixel, layer, selection) in enumerate(zip(pixels, layers, selected), 1)
    ]
    return {
        "points": points,
        "layers": [
            {"layer": layer, "N_h": int(total), "n_h": int(count)}
            for layer, (total, count) in enumerate(zip(counts, sampled))
        ],
    }
