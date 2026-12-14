"""Read a classified GeoTIFF into the Seed 47 evaluation grid."""

from dataclasses import dataclass
import math
from operator import index
from pathlib import Path
from typing import Iterable
from xml.etree import ElementTree

import numpy as np
import rasterio
from rasterio.crs import CRS
from rasterio.io import MemoryFile
from rasterio.shutil import copy as copy_raster
from rasterio.transform import Affine
from rasterio.warp import Resampling, reproject


class GridError(ValueError):
    """The raster or grid cannot define the requested evaluation domain."""


@dataclass(frozen=True)
class GridSpec:
    """Grid geometry in its own CRS, with a corner-based affine transform."""

    crs: CRS
    transform: Affine
    width: int
    height: int

    def __post_init__(self):
        if not self.crs:
            raise GridError("grid is missing a CRS")
        if self.width <= 0 or self.height <= 0:
            raise GridError("grid width and height must be positive")
        if not all(map(math.isfinite, self.transform[:6])) or self.transform.determinant == 0:
            raise GridError("grid must have a finite, invertible affine transform")

    @property
    def shape(self) -> tuple[int, int]:
        return self.height, self.width

    @property
    def bounds(self) -> tuple[float, float, float, float]:
        """Return the full grid envelope as (min_x, min_y, max_x, max_y)."""
        corners = (
            (0, 0), (self.width, 0), (0, self.height), (self.width, self.height)
        )
        xs, ys = zip(*(self.transform @ corner for corner in corners))
        return min(xs), min(ys), max(xs), max(ys)


@dataclass(frozen=True)
class EvaluationGrid:
    """Aligned 1-D arrays over the true cells of the 2-D valid mask."""

    spec: GridSpec
    source_nodata: int | float | None
    valid_mask: np.ndarray
    rows: np.ndarray
    cols: np.ndarray
    product: np.ndarray

    def center_coordinates(self) -> tuple[np.ndarray, np.ndarray]:
        """Return x and y in the evaluation CRS, in valid pixel order."""
        return self.spec.transform @ (self.cols + 0.5, self.rows + 0.5)

    def metadata(self) -> dict:
        """Return JSON-serializable evaluation geometry and population size."""
        return {
            "crs": self.spec.crs.to_string(),
            "transform": self.spec.transform[:6],
            "width": self.spec.width,
            "height": self.spec.height,
            "bounds": self.spec.bounds,
            "valid_pixel_count": int(self.product.size),
        }


def _read_nodata(dataset, dtype: np.dtype) -> int | float | None:
    nodata = dataset.nodata
    if dtype.name in ("int64", "uint64"):
        # Rasterio exposes NoData as a double. For 64-bit integers it can
        # round the value or even return None, while GDAL's VRT keeps the
        # exact metadata needed when a separate band mask is also present.
        with MemoryFile(ext=".vrt") as vrt:
            copy_raster(dataset, vrt.name, driver="VRT")
            exact = ElementTree.fromstring(vrt.read()).findtext("VRTRasterBand/NoDataValue")
        if exact is not None:
            try:
                return int(exact)
            except ValueError:
                pass
    return nodata


def _exclude_nodata(
    values: np.ndarray, valid_mask: np.ndarray, nodata: int | float | None
) -> None:
    if nodata is None:
        return
    if math.isnan(nodata):
        valid_mask &= ~np.isnan(values)
    elif values.dtype.kind in "iu":
        if math.isfinite(nodata) and int(nodata) == nodata:
            valid_mask &= values != int(nodata)
    else:
        valid_mask &= values != nodata


def _validate_codes(
    product: np.ndarray, legend_codes: Iterable[int], path: str | Path
) -> np.ndarray:
    if product.size == 0:
        raise GridError(f"{path}: no valid pixels in the source raster")
    if product.dtype.kind not in "iuf" or (
        product.dtype.kind == "f"
        and (not np.isfinite(product).all() or not np.equal(product, np.trunc(product)).all())
    ):
        raise GridError(f"{path}: valid pixels must contain finite integer product codes")

    try:
        allowed_codes = {index(code) for code in legend_codes}
    except TypeError as error:
        raise GridError("legend must provide integer product codes") from error
    codes = np.unique(product)
    missing_codes = [int(code) for code in codes if int(code) not in allowed_codes]
    if missing_codes:
        raise GridError(f"{path}: legend is missing product codes {missing_codes}")
    return codes


def _reproject_population(
    valid_mask: np.ndarray,
    product: np.ndarray,
    codes: np.ndarray,
    source: GridSpec,
    target: GridSpec,
) -> tuple[np.ndarray, np.ndarray]:
    # Zero represents invalid cells during the warp. Positive labels index
    # the source codes, preserving their exact values and dtype on return.
    source_labels = np.zeros(source.shape, dtype=np.uint32)
    source_labels[valid_mask] = np.searchsorted(codes, product) + 1
    target_labels = np.zeros(target.shape, dtype=source_labels.dtype)
    reproject(
        source_labels,
        target_labels,
        src_transform=source.transform,
        src_crs=source.crs,
        dst_transform=target.transform,
        dst_crs=target.crs,
        dst_nodata=0,
        resampling=Resampling.nearest,
    )
    target_mask = target_labels != 0
    return target_mask, codes[target_labels[target_mask] - 1]


def read_evaluation_grid(
    path: str | Path,
    legend_codes: Iterable[int],
    *,
    target: GridSpec | None = None,
    extra_nodata: Iterable[int | float] = (),
) -> EvaluationGrid:
    """Read and validate a product raster, optionally onto a specified grid.

    A legend mapping with integer keys can be passed directly as legend_codes.
    With no target, the source geometry is used. Specify the exact target CRS,
    transform and dimensions to align to another grid. Validity combines the
    raster's band mask, declared NoData and any additional task NoData values.
    """
    with rasterio.open(path) as dataset:
        if dataset.driver != "GTiff" or dataset.count != 1:
            raise GridError(f"{path}: expected a single-band classification GeoTIFF")
        if not dataset.crs:
            raise GridError(f"{path}: source GeoTIFF is missing a CRS")
        source = GridSpec(dataset.crs, dataset.transform, dataset.width, dataset.height)
        values = dataset.read(1)
        nodata = _read_nodata(dataset, values.dtype)
        valid_mask = dataset.read_masks(1) != 0

    _exclude_nodata(values, valid_mask, nodata)
    for value in extra_nodata:
        _exclude_nodata(values, valid_mask, value)
    product = values[valid_mask]
    codes = _validate_codes(product, legend_codes, path)

    spec = source
    if target is not None and target != source:
        spec = target
        valid_mask, product = _reproject_population(valid_mask, product, codes, source, target)
        if product.size == 0:
            raise GridError(f"{path}: no valid pixels in the target grid")

    rows, cols = np.nonzero(valid_mask)
    return EvaluationGrid(spec, nodata, valid_mask, rows, cols, product)
