"""Locate the GIS data bundled with the private Windows Python runtime."""

import os
from pathlib import Path


# Keep the wheel's rasterio data separate from the desktop GDAL and PROJ data.
_rasterio = Path(__file__).resolve().parent / "rasterio"
os.environ["GDAL_DATA"] = str(_rasterio / "gdal_data")
os.environ["PROJ_DATA"] = str(_rasterio / "proj_data")
