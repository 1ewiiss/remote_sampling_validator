"""Fetch Sentinel-2 L1C spectra aligned to a Seed 47 evaluation grid."""

from contextlib import redirect_stderr, redirect_stdout
from dataclasses import asdict, dataclass, fields
from http.client import IncompleteRead
import math
import time


PRODUCT_COLLECTION = "COPERNICUS/S2_HARMONIZED"
QA_COLLECTION = "GOOGLE/CLOUD_SCORE_PLUS/V1/S2_HARMONIZED"
TRAINING_RECIPE = "sichuan_rl_2018_105_v1"
TRAINING_HALO = 16
OPTICAL_BANDS = ("B2", "B3", "B4", "B8", "B11", "B12")
SEASONS = ("S1", "S2", "S3", "S4")
SPECTRAL_BANDS = tuple(f"{season}_{band}" for season in SEASONS for band in OPTICAL_BANDS)
DOWNLOAD_BANDS = (*SPECTRAL_BANDS, *(f"annual_{band}" for band in OPTICAL_BANDS))
AFFINE_KEYS = ("scaleX", "shearX", "translateX", "shearY", "scaleY", "translateY")
NODATA = -9999.0
MAX_ATTEMPTS = 3
TIMEOUT_SECONDS = 90


class GeeError(RuntimeError):
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code


@dataclass(frozen=True)
class GeeConfig:
    """Optical defaults from the original Sichuan 2018 extraction script."""

    qa_band: str = "cs_cdf"
    clear_threshold: float = 0.60
    min_clear_observations: int = 3
    dn_divisor: float = 10000.0
    resampling: str = "bilinear"
    window_size: int = 256

    @classmethod
    def from_request(cls, options):
        if not isinstance(options, dict):
            raise ValueError("gee_config must be an object")
        unknown = options.keys() - {field.name for field in fields(cls)}
        if unknown:
            raise ValueError(f"unknown gee_config fields: {', '.join(sorted(unknown))}")
        config = cls(**options)
        if config.qa_band not in ("cs", "cs_cdf"):
            raise ValueError("qa_band must be cs or cs_cdf")
        threshold = config.clear_threshold
        if type(threshold) not in (int, float) or not 0 <= threshold <= 1:
            raise ValueError("clear_threshold must be in [0, 1]")
        minimum = config.min_clear_observations
        if type(minimum) is not int or minimum < 1:
            raise ValueError("min_clear_observations must be a positive integer")
        divisor = config.dn_divisor
        try:
            valid_divisor = type(divisor) in (int, float) and divisor > 0 and math.isfinite(divisor)
        except OverflowError:
            valid_divisor = False
        if not valid_divisor:
            raise ValueError("dn_divisor must be positive and finite")
        if config.resampling not in ("nearest", "bilinear"):
            raise ValueError("resampling must be nearest or bilinear")
        # 30 float32 bands at 512 x 512 use 30 MiB before compression.
        if type(config.window_size) is not int or not 1 <= config.window_size <= 512:
            raise ValueError("window_size must be an integer in [1, 512]")
        return config


def date_boundaries(year):
    return [f"{year:04d}-{month:02d}-01" for month in (1, 4, 7, 10)] + [f"{year + 1:04d}-01-01"]


def _prepare_image(ee, spec, year, config):
    # Match the training grid: project each scene onto the full grid with
    # a halo before taking medians, regardless of the download window size.
    padded = spec.transform * spec.transform.translation(-TRAINING_HALO, -TRAINING_HALO)
    geo = {"crs": spec.crs.to_string(), "crsTransform": list(padded[:6])}
    xmin, ymin, xmax, ymax = spec.bounds
    pad_x = TRAINING_HALO * (abs(padded.a) + abs(padded.b))
    pad_y = TRAINING_HALO * (abs(padded.d) + abs(padded.e))
    area = ee.Geometry.Rectangle([xmin - pad_x, ymin - pad_y, xmax + pad_x, ymax + pad_y],
                                 proj=geo["crs"], geodesic=False)
    dates = date_boundaries(year)
    qa = ee.ImageCollection(QA_COLLECTION).filterBounds(area).filterDate(dates[0], dates[-1])
    source = ee.ImageCollection(PRODUCT_COLLECTION).filterBounds(area).filterDate(dates[0], dates[-1])
    linked = source.linkCollection(qa, [config.qa_band], matchPropertyName="system:index")

    def reflectance(scene):
        clear = scene.select(config.qa_band).reproject(**geo).gte(config.clear_threshold)
        optical = scene.select(list(OPTICAL_BANDS)).multiply(1 / config.dn_divisor)
        if config.resampling == "bilinear":
            optical = optical.resample("bilinear")
        optical = optical.reproject(**geo).clip(area)
        common = optical.mask().reduce(ee.Reducer.min())
        return optical.updateMask(common.And(clear)).copyProperties(scene, ["system:time_start"])

    masked = linked.map(reflectance)
    # Give even an empty period all six bands without adding an observation.
    empty = (ee.Image.constant([0.0] * len(OPTICAL_BANDS)).rename(list(OPTICAL_BANDS))
             .toFloat().reproject(**geo).selfMask())
    placeholder = ee.ImageCollection.fromImages([empty])

    def quarterly(start, end, season):
        scenes = placeholder.merge(masked.filterDate(start, end))
        count = scenes.select(OPTICAL_BANDS[0]).count().unmask(0, False)
        names = [f"{season}_{band}" for band in OPTICAL_BANDS]
        return scenes.median().updateMask(count.gte(config.min_clear_observations)).rename(names)

    periods = [quarterly(dates[i], dates[i + 1], season) for i, season in enumerate(SEASONS)]
    # The annual median accepts even one clear observation with common band coverage.
    periods.append(placeholder.merge(masked).median().rename([f"annual_{band}" for band in OPTICAL_BANDS]))
    # GeoTIFF pixel downloads can encode masked data as zero. Preserve valid zero
    # reflectance by replacing missing values explicitly, including outside scene footprints.
    return ee.Image.cat(*periods).select(list(DOWNLOAD_BANDS)).toFloat().unmask(NODATA, False)


def _window_request(spec, image, row, col, height, width):
    transform = spec.transform.translation(col, row)
    transform = spec.transform * transform
    authority = spec.crs.to_authority()
    crs = {"crsCode": ":".join(authority)} if authority else {"crsWkt": spec.crs.to_wkt()}
    return {
        "expression": image,
        "fileFormat": "GEO_TIFF",
        "bandIds": list(DOWNLOAD_BANDS),
        "grid": {
            **crs,
            "dimensions": {"width": width, "height": height},
            "affineTransform": dict(zip(AFFINE_KEYS, transform[:6])),
        },
    }, transform


def _decode_window(payload, spec, transform, height, width):
    import numpy as np
    from rasterio.io import MemoryFile

    with MemoryFile(payload) as memory, memory.open() as dataset:
        if dataset.driver != "GTiff" or dataset.count != len(DOWNLOAD_BANDS) or dataset.shape != (height, width):
            raise GeeError("gee_alignment", "GeoTIFF 的波段数或窗口尺寸不符合请求。")
        if dataset.crs != spec.crs or not dataset.transform.almost_equals(transform, precision=1e-8):
            raise GeeError("gee_alignment", "GeoTIFF 的 CRS 或仿射变换不符合请求。")
        for name, expected in zip(dataset.descriptions, DOWNLOAD_BANDS):
            if name and name != expected:
                raise GeeError("gee_alignment", f"GeoTIFF 波段顺序不符：预期 {expected}，收到 {name}。")
        if any(np.dtype(dtype).kind not in "iuf" for dtype in dataset.dtypes):
            raise GeeError("gee_alignment", "GeoTIFF 的波段须为实数。")
        values = dataset.read(out_dtype="float32", masked=True).filled(np.nan)
    values[(values == NODATA) | ~np.isfinite(values)] = np.nan
    return values


def _failure_kind(error):
    from google.auth.exceptions import RefreshError, TransportError
    from httplib2 import ServerNotFoundError
    from requests.exceptions import ConnectionError as RequestsConnectionError, Timeout

    while error is not None:
        status = getattr(getattr(error, "resp", None), "status", None)
        if status == 403:
            # The Google API also uses 403 for retryable request rate limits.
            details = getattr(error, "error_details", None)
            if isinstance(details, list) and any(
                isinstance(detail, dict)
                and detail.get("reason") in ("rateLimitExceeded", "userRateLimitExceeded")
                for detail in details
            ):
                return "transient"
        if status in (401, 403) or isinstance(error, RefreshError):
            return "auth"
        if status in (408, 429, 500, 502, 503, 504) or isinstance(
            error, (TimeoutError, ConnectionError, IncompleteRead, TransportError,
                    RequestsConnectionError, Timeout, ServerNotFoundError)
        ):
            return "transient"
        error = error.__cause__ or error.__context__
    return "other"


def _login_required(error):
    """Distinguish missing/expired credentials from a project permission error."""
    original = error
    text = str(error).lower()
    while error is not None:
        status = getattr(getattr(error, "resp", None), "status", None)
        if status in (401, 403):
            return status == 401
        error = error.__cause__ or error.__context__
    if _failure_kind(original) == "auth":
        return True
    return any(token in text for token in
               ("authoriz", "authenticat", "credential", "oauth", "refresh token"))


def _initialize_ee(ee, project, http_transport, progress):
    def initialize():
        with redirect_stdout(None), redirect_stderr(None):
            ee.Initialize(project=project, http_transport=http_transport)

    try:
        initialize()
        return
    except Exception as error:
        kind = _failure_kind(error)
        if kind == "transient":
            raise GeeError("gee_initialize_failed", "连接 GEE 失败，请检查网络后重试。") from error
        if not _login_required(error):
            raise GeeError(
                "gee_auth_failed",
                "GEE 项目没有访问权限，请检查项目 ID 及项目权限。",
            ) from error

    progress("gee_auth", 12)
    try:
        with redirect_stdout(None), redirect_stderr(None):
            ee.Authenticate(auth_mode="localhost")
    except Exception as error:
        raise GeeError("gee_auth_failed", "GEE 登录未完成，请完成浏览器授权后重试。") from error
    progress("gee_initialize", 13)
    try:
        initialize()
    except Exception as error:
        if _failure_kind(error) == "transient":
            raise GeeError("gee_initialize_failed", "登录成功但连接 GEE 失败，请检查网络后重试。") from error
        raise GeeError(
            "gee_auth_failed",
            "GEE 授权后仍无法访问项目，请检查项目 ID、权限和 Earth Engine API。",
        ) from error


def _download_window(ee, request, spec, transform, row, col, height, width):
    from rasterio.errors import RasterioIOError

    for attempt in range(1, MAX_ATTEMPTS + 1):
        try:
            payload = ee.data.computePixels(request)
        except Exception as error:
            kind = _failure_kind(error)
            if kind == "auth":
                raise GeeError("gee_auth_failed", "GEE 凭证或项目没有取数权限。") from error
            if kind == "transient" and attempt < MAX_ATTEMPTS:
                time.sleep(2 ** (attempt - 1))
                continue
            detail = type(error).__name__
            raise GeeError("gee_download_failed",
                           f"窗口行 {row}、列 {col} 下载失败（尝试 {attempt} 次）：{detail}") from error
        try:
            return _decode_window(payload, spec, transform, height, width), attempt - 1
        except GeeError as error:
            raise GeeError(error.code, f"窗口行 {row}、列 {col}：{error}") from error
        except RasterioIOError as error:
            raise GeeError("gee_download_failed", f"窗口行 {row}、列 {col} 未收到可读 GeoTIFF。") from error


def fetch_spectral_cube(grid, project, year, config, *, progress):
    """Return float32 S1–S4 spectra and per-season diagnostics over valid pixels."""
    import ee
    import httplib2
    import numpy as np

    progress("gee_initialize", 10)
    try:
        ee.data.setMaxRetries(0)  # Bound the attempts at the window level.
        _initialize_ee(ee, project, httplib2.Http(timeout=TIMEOUT_SECONDS), progress)
    except Exception as error:
        if isinstance(error, GeeError):
            raise
        raise GeeError("gee_initialize_failed", "无法初始化 GEE 项目。") from error

    progress("gee_composite", 15)
    try:
        image = _prepare_image(ee, grid.spec, year, config)
    except ee.EEException as error:
        raise GeeError("gee_composite_failed", "无法构建 GEE 光谱合成，请检查年份及区域。") from error

    spec = grid.spec
    cube = np.full((len(SPECTRAL_BANDS), *spec.shape), np.nan, dtype=np.float32)
    seasonal_counts = np.zeros((len(SEASONS), 3), dtype=np.int64)
    has_observations = False
    downloaded = skipped = retries = 0
    step = config.window_size
    windows = ((spec.height + step - 1) // step) * ((spec.width + step - 1) // step)
    last_percent = 20
    progress("gee_download", last_percent)
    for row in range(0, spec.height, step):
        for col in range(0, spec.width, step):
            height, width = min(step, spec.height - row), min(step, spec.width - col)
            window = np.s_[row:row + height, col:col + width]
            valid = grid.valid_mask[window]
            if valid.any():
                request, transform = _window_request(spec, image, row, col, height, width)
                tile, retried = _download_window(ee, request, spec, transform, row, col, height, width)
                downloaded += 1
                retries += retried
                quarterly = tile[:len(SPECTRAL_BANDS)].reshape(len(SEASONS), len(OPTICAL_BANDS), height, width)
                annual = tile[len(SPECTRAL_BANDS):]
                missing = np.isnan(quarterly)
                fallback = missing & np.isfinite(annual)
                np.copyto(quarterly, annual, where=fallback)
                seasonal_counts[:, 0] += np.count_nonzero(missing.any(axis=1) & valid, axis=(1, 2))
                seasonal_counts[:, 1] += np.count_nonzero(fallback.any(axis=1) & valid, axis=(1, 2))
                seasonal_counts[:, 2] += np.count_nonzero(np.isnan(quarterly).any(axis=1) & valid, axis=(1, 2))
                has_observations |= bool((np.isfinite(quarterly).any(axis=(0, 1)) & valid).any())
                quarterly[..., ~valid] = np.nan
                cube[:, window[0], window[1]] = tile[:len(SPECTRAL_BANDS)]
            else:
                skipped += 1
            percent = 20 + 40 * (downloaded + skipped) // windows
            if percent > last_percent:
                progress("gee_download", percent)
                last_percent = percent

    progress("gee_observations", 65)
    if not has_observations:
        raise GeeError("gee_no_observations", "有效域内没有可用的季度或年度清晰光谱观测。")

    population = int(grid.product.size)
    seasons = []
    dates = date_boundaries(year)
    for i, season in enumerate(SEASONS):
        counts = seasonal_counts[i].tolist()
        statistics = {"season": season, "start": dates[i], "end_exclusive": dates[i + 1]}
        for name, count in zip(("quarter_missing", "annual_fallback", "final_missing"), counts):
            statistics[f"{name}_pixels"] = count
            statistics[f"{name}_fraction"] = count / population
        seasons.append(statistics)
    return cube, {
        "project": project,
        "year": year,
        "config": {
            **asdict(config), "reference_recipe": TRAINING_RECIPE, "halo_pixels": TRAINING_HALO,
            "product_collection": PRODUCT_COLLECTION, "qa_collection": QA_COLLECTION,
            "qa_match_property": "system:index", "qa_resampling": "nearest",
            "observation_support": "all_six_optical_bands",
            "quarter_reducer": "median", "annual_reducer": "median", "annual_min_clear_observations": 1,
            "unfilled_policy": "nan_for_b_imputation",
        },
        "band_order": list(SPECTRAL_BANDS),
        "valid_pixel_count": population,
        "missing_definition": "Per season, valid product pixels with any missing or annual-filled optical band.",
        "seasons": seasons,
        "downloaded_windows": downloaded,
        "skipped_empty_windows": skipped,
        "window_retries": retries,
    }
