"""Seed 47 spectral-raster fixtures."""

from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from xml.etree import ElementTree

import numpy as np
import rasterio
from rasterio.crs import CRS
from rasterio.io import MemoryFile
from rasterio.shutil import copy as copy_raster
from rasterio.transform import Affine

from python.seed47.grid import GridSpec
from python.seed47 import sampling


class SpectralCubeTests(unittest.TestCase):
    def test_uint64_nodata_with_explicit_mask_is_not_rounded(self):
        nodata = 2**60 + 1
        source_values = np.ones((24, 1, 3), dtype=np.uint64)
        source_values[0, 0] = [2**60, nodata, 7]

        with TemporaryDirectory() as directory:
            root = Path(directory)
            source_path = root / "source.tif"
            tagged_path = root / "tagged.tif"
            with rasterio.Env(GDAL_TIFF_INTERNAL_MASK=True):
                with rasterio.open(
                    source_path,
                    "w",
                    driver="GTiff",
                    width=3,
                    height=1,
                    count=24,
                    dtype="uint64",
                    crs=CRS.from_epsg(32648),
                    transform=Affine(10, 0, 500000, 0, -10, 4100000),
                ) as dataset:
                    dataset.write(source_values)
                    dataset.write_mask(np.ones((1, 3), dtype=bool))
                with MemoryFile(ext=".vrt") as vrt:
                    copy_raster(source_path, vrt.name, driver="VRT")
                    metadata = ElementTree.fromstring(vrt.read())
                for band in metadata.findall("VRTRasterBand"):
                    ElementTree.SubElement(band, "NoDataValue").text = str(nodata)
                with MemoryFile(ElementTree.tostring(metadata), ext=".vrt") as vrt:
                    copy_raster(vrt.name, tagged_path, driver="GTiff")

            spec = GridSpec(
                CRS.from_epsg(32648),
                Affine(10, 0, 500000, 0, -10, 4100000),
                3,
                1,
            )
            cube = sampling.read_spectral_cube(
                tagged_path, SimpleNamespace(spec=spec)
            )

            self.assertEqual(cube.dtype, np.float32)
            self.assertEqual(cube[0, 0, 0], np.float32(2**60))
            self.assertTrue(np.isnan(cube[0, 0, 1]))
            self.assertEqual(cube[0, 0, 2], 7.0)
            np.testing.assert_array_equal(cube[1:], 1.0)


if __name__ == "__main__":
    unittest.main()
