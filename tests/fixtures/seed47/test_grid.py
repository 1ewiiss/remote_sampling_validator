"""Day 3 offline fixtures. Run from the repository root with the locked Python.

    out/seed47-python310/python.exe -B -m unittest discover -s tests/fixtures/seed47 -p test_grid.py -v

Each test writes a small GeoTIFF in a temporary directory.
"""

import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from xml.etree import ElementTree

import numpy as np
import rasterio
from rasterio.crs import CRS
from rasterio.io import MemoryFile
from rasterio.shutil import copy as copy_raster
from rasterio.transform import Affine

from python.seed47.grid import GridError, GridSpec, read_evaluation_grid


UTM = CRS.from_epsg(32648)
NATIVE_TRANSFORM = Affine(10, 0, 500000, 0, -10, 4100000)


class EvaluationGridTests(unittest.TestCase):
    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.tiff = Path(directory.name) / "product.tif"

    def write_tiff(
        self, product, *, crs=UTM, transform=NATIVE_TRANSFORM, nodata=None, mask=None
    ):
        with rasterio.Env(GDAL_TIFF_INTERNAL_MASK=True):
            with rasterio.open(
                self.tiff,
                "w",
                driver="GTiff",
                width=product.shape[1],
                height=product.shape[0],
                count=1,
                dtype=product.dtype,
                crs=crs,
                transform=transform,
                nodata=nodata,
            ) as dataset:
                dataset.write(product, 1)
                if mask is not None:
                    dataset.write_mask(mask)

    def test_source_mask_nodata_legitimate_zero_and_row_major_centers(self):
        product = np.array([[0, 7, 255, 42], [2, 255, 7, 0], [88, 2, 0, 7]], dtype=np.uint8)
        self.write_tiff(
            product,
            nodata=255,
            mask=np.array(
                [[True, True, True, False], [True, True, True, True], [False, True, True, True]]
            ),
        )

        grid = read_evaluation_grid(self.tiff, {0: "water", 2: "bare", 7: "forest"})

        self.assertEqual(grid.source_nodata, 255)
        self.assertEqual(grid.spec, GridSpec(UTM, NATIVE_TRANSFORM, 4, 3))
        np.testing.assert_array_equal(
            grid.valid_mask,
            [[True, True, False, False], [True, False, True, True], [False, True, True, True]],
        )
        np.testing.assert_array_equal(grid.rows, [0, 0, 1, 1, 1, 2, 2, 2])
        np.testing.assert_array_equal(grid.cols, [0, 1, 0, 2, 3, 1, 2, 3])
        np.testing.assert_array_equal(grid.product, [0, 7, 2, 7, 0, 2, 0, 7])
        self.assertEqual(grid.product.dtype, product.dtype)
        x, y = grid.center_coordinates()
        np.testing.assert_array_equal(
            x, [500005, 500015, 500005, 500025, 500035, 500015, 500025, 500035]
        )
        np.testing.assert_array_equal(
            y, [4099995, 4099995, 4099985, 4099985, 4099985, 4099975, 4099975, 4099975]
        )
        self.assertEqual(
            json.loads(json.dumps(grid.metadata(), allow_nan=False)),
            {
                "crs": "EPSG:32648",
                "transform": [10, 0, 500000, 0, -10, 4100000],
                "width": 4,
                "height": 3,
                "bounds": [500000, 4099970, 500040, 4100000],
                "valid_pixel_count": 8,
            },
        )

    def test_declared_zero_nodata_excludes_zero_even_when_legend_allows_it(self):
        self.write_tiff(np.array([[0, 7]], dtype=np.uint8), nodata=0)
        grid = read_evaluation_grid(self.tiff, {0, 7})
        np.testing.assert_array_equal(grid.valid_mask, [[False, True]])
        np.testing.assert_array_equal(grid.product, [7])

    def test_task_supplied_nodata_and_declared_nan(self):
        self.write_tiff(np.array([[np.nan, 0, -9, 7]], dtype=np.float32), nodata=np.nan)
        grid = read_evaluation_grid(self.tiff, {0, 7}, extra_nodata=(-9,))
        self.assertTrue(np.isnan(grid.source_nodata))
        np.testing.assert_array_equal(grid.valid_mask, [[False, True, False, True]])
        np.testing.assert_array_equal(grid.product, [0, 7])

    def test_exact_64_bit_nodata_with_explicit_mask(self):
        nodata = 2**60 + 1
        product = np.array([[0, nodata - 1, nodata]], dtype=np.uint64)
        self.write_tiff(product, mask=np.ones(product.shape, dtype=bool))
        tagged_tiff = self.tiff.with_name("tagged.tif")

        # Use GDAL's integer NoData metadata when creating the fixture.
        with rasterio.Env(GDAL_TIFF_INTERNAL_MASK=True):
            with MemoryFile(ext=".vrt") as vrt:
                copy_raster(self.tiff, vrt.name, driver="VRT")
                metadata = ElementTree.fromstring(vrt.read())
            band = metadata.find("VRTRasterBand")
            ElementTree.SubElement(band, "NoDataValue").text = str(nodata)
            with MemoryFile(ElementTree.tostring(metadata), ext=".vrt") as vrt:
                copy_raster(vrt.name, tagged_tiff, driver="GTiff")

        grid = read_evaluation_grid(tagged_tiff, {0, nodata - 1})
        self.assertEqual(grid.source_nodata, nodata)
        np.testing.assert_array_equal(grid.valid_mask, [[True, True, False]])
        np.testing.assert_array_equal(grid.product, product[0, :2])

    def test_max_uint64_nodata_with_explicit_mask(self):
        nodata = 2**64 - 1
        product = np.array([[0, nodata - 1, nodata]], dtype=np.uint64)
        self.write_tiff(product, mask=np.ones(product.shape, dtype=bool))
        tagged_tiff = self.tiff.with_name("tagged-max.tif")

        with rasterio.Env(GDAL_TIFF_INTERNAL_MASK=True):
            with MemoryFile(ext=".vrt") as vrt:
                copy_raster(self.tiff, vrt.name, driver="VRT")
                metadata = ElementTree.fromstring(vrt.read())
            band = metadata.find("VRTRasterBand")
            ElementTree.SubElement(band, "NoDataValue").text = str(nodata)
            with MemoryFile(ElementTree.tostring(metadata), ext=".vrt") as vrt:
                copy_raster(vrt.name, tagged_tiff, driver="GTiff")

        grid = read_evaluation_grid(tagged_tiff, {0, nodata - 1})
        self.assertEqual(grid.source_nodata, nodata)
        np.testing.assert_array_equal(grid.valid_mask, [[True, True, False]])
        np.testing.assert_array_equal(grid.product, product[0, :2])

    def test_missing_crs(self):
        self.write_tiff(np.array([[0]], dtype=np.uint8), crs=None)
        with self.assertRaisesRegex(GridError, "source GeoTIFF is missing a CRS"):
            read_evaluation_grid(self.tiff, {0})

    def test_no_valid_source_pixels(self):
        self.write_tiff(np.array([[255]], dtype=np.uint8), nodata=255)
        with self.assertRaisesRegex(GridError, "no valid pixels in the source raster"):
            read_evaluation_grid(self.tiff, {0})

    def test_legend_missing_codes_including_zero(self):
        self.write_tiff(np.array([[7, 0, 2]], dtype=np.uint8))
        with self.assertRaisesRegex(GridError, r"legend is missing product codes \[0, 2\]"):
            read_evaluation_grid(self.tiff, {7})

    def test_fractional_code(self):
        self.write_tiff(np.array([[2.25]], dtype=np.float32))
        with self.assertRaisesRegex(GridError, "finite integer product codes"):
            read_evaluation_grid(self.tiff, {2})

    def test_rotated_grid_centers_and_bounds(self):
        transform = Affine(10, 2, 100, 3, -10, 200)
        self.write_tiff(np.zeros((2, 2), dtype=np.uint8), transform=transform)
        grid = read_evaluation_grid(self.tiff, {0})
        self.assertEqual(grid.spec.bounds, (100, 180, 124, 206))
        x, y = grid.center_coordinates()
        np.testing.assert_array_equal(x, [106, 116, 108, 118])
        np.testing.assert_array_equal(y, [196.5, 199.5, 186.5, 189.5])

    def test_regrid_nearest_with_mask_nodata_and_outside_coverage(self):
        self.write_tiff(
            np.array([[0, 255, 7], [2, 42, 0]], dtype=np.uint8),
            transform=Affine(10, 0, 100, 0, -10, 220),
            nodata=255,
            mask=np.array([[True, True, True], [True, False, True]]),
        )
        target = GridSpec(UTM, Affine(5, 0, 95, 0, -5, 225), 8, 6)
        grid = read_evaluation_grid(self.tiff, {0, 2, 7}, target=target)
        expected = np.array(
            [
                [-1, -1, -1, -1, -1, -1, -1, -1],
                [-1,  0,  0, -1, -1,  7,  7, -1],
                [-1,  0,  0, -1, -1,  7,  7, -1],
                [-1,  2,  2, -1, -1,  0,  0, -1],
                [-1,  2,  2, -1, -1,  0,  0, -1],
                [-1, -1, -1, -1, -1, -1, -1, -1],
            ]
        )
        self.assertEqual(grid.spec, target)
        self.assertEqual(grid.spec.bounds, (95, 195, 135, 225))
        np.testing.assert_array_equal(grid.valid_mask, expected != -1)
        np.testing.assert_array_equal(grid.rows, np.where(expected != -1)[0])
        np.testing.assert_array_equal(grid.cols, np.where(expected != -1)[1])
        np.testing.assert_array_equal(grid.product, expected[expected != -1])

    def test_reproject_preserves_wide_codes_and_mask(self):
        wide = 2**60 + 1
        product = np.array([[0, wide], [wide + 1, 7]], dtype=np.uint64)
        self.write_tiff(
            product,
            crs=CRS.from_epsg(4326),
            transform=Affine(0.001, 0, 0, 0, -0.001, 0.002),
            mask=np.array([[True, True], [True, False]]),
        )
        target = GridSpec(CRS.from_epsg(3857), Affine(100, 0, 0, 0, -100, 200), 2, 2)
        grid = read_evaluation_grid(self.tiff, {0, wide, wide + 1}, target=target)
        np.testing.assert_array_equal(grid.valid_mask, [[True, True], [True, False]])
        np.testing.assert_array_equal(
            grid.product, np.array([0, wide, wide + 1], dtype=np.uint64)
        )
        self.assertEqual(grid.product.dtype, product.dtype)
        self.assertEqual(grid.metadata()["crs"], "EPSG:3857")
        x, y = grid.center_coordinates()
        np.testing.assert_array_equal(x, [50, 150, 50])
        np.testing.assert_array_equal(y, [150, 150, 50])

    def test_nonoverlapping_target(self):
        self.write_tiff(np.array([[0]], dtype=np.uint8))
        target = GridSpec(UTM, Affine(10, 0, 510000, 0, -10, 4100000), 1, 1)
        with self.assertRaisesRegex(GridError, "no valid pixels in the target grid"):
            read_evaluation_grid(self.tiff, {0}, target=target)


if __name__ == "__main__":
    unittest.main()
