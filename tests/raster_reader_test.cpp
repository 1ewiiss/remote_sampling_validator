#include "../src/core/raster_reader.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>

#include <cpl_conv.h>
#include <gdal_priv.h>
#include <ogr_spatialref.h>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QString>

namespace {

bool IsNearlyEqual(double left, double right) {
    return std::abs(left - right) < 1e-9;
}

bool ExpectTrue(bool condition, const char* message) {
    if (condition) {
        return true;
    }

    std::cerr << "FAIL: " << message << '\n';
    return false;
}

bool ExpectEqual(int actual, int expected, const char* message) {
    if (actual == expected) {
        return true;
    }

    std::cerr << "FAIL: " << message << ", expected " << expected << ", actual " << actual << '\n';
    return false;
}

bool ExpectEqual(const QString& actual, const QString& expected, const char* message) {
    if (actual == expected) {
        return true;
    }

    std::cerr << "FAIL: " << message << ", expected " << expected.toStdString() << ", actual "
              << actual.toStdString() << '\n';
    return false;
}

bool ExpectNear(double actual, double expected, const char* message) {
    if (IsNearlyEqual(actual, expected)) {
        return true;
    }

    std::cerr << "FAIL: " << message << ", expected " << expected << ", actual " << actual << '\n';
    return false;
}

QString TestRasterPath() {
    const auto path = std::filesystem::temp_directory_path() / "remote_sampling_validator_raster_reader_test.tif";
    return QString::fromStdWString(path.wstring());
}

QString TestUnprojectedRasterPath() {
    const auto path = std::filesystem::temp_directory_path() / "remote_sampling_validator_unprojected_test.tif";
    return QString::fromStdWString(path.wstring());
}

QString TestUnsupportedPath() {
    const auto path = std::filesystem::temp_directory_path() / "remote_sampling_validator_unsupported_test.txt";
    return QString::fromStdWString(path.wstring());
}

void ConfigureProjData() {
    const QByteArray local_app_data = qgetenv("LOCALAPPDATA");
    if (local_app_data.isEmpty()) {
        return;
    }

    const QString proj_data_path = QString::fromLocal8Bit(local_app_data)
                                       + "/vcpkg/remote_sampling_validator/x64-windows-v142/share/proj";
    if (QDir(proj_data_path).exists()) {
        CPLSetConfigOption("PROJ_DATA", proj_data_path.toUtf8().constData());
    }
}

bool CreateTestGeoTiff(const QString& file_path) {
    ConfigureProjData();
    GDALAllRegister();
    QFile::remove(file_path);

    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    if (driver == nullptr) {
        std::cerr << "FAIL: GTiff driver is not available\n";
        return false;
    }

    GDALDataset* dataset = driver->Create(file_path.toUtf8().constData(), 4, 3, 1, GDT_UInt16, nullptr);
    if (dataset == nullptr) {
        std::cerr << "FAIL: could not create test GeoTIFF\n";
        return false;
    }

    double geo_transform[6] = {100.0, 10.0, 2.0, 200.0, 1.0, -20.0};
    dataset->SetGeoTransform(geo_transform);

    OGRSpatialReference spatial_reference;
    spatial_reference.SetWellKnownGeogCS("WGS84");
    char* projection_wkt = nullptr;
    spatial_reference.exportToWkt(&projection_wkt);
    dataset->SetProjection(projection_wkt);
    CPLFree(projection_wkt);

    std::array<std::uint16_t, 12> values = {
        11, 12, 13, 14,
        21, 22, 23, 24,
        31, 32, 33, 34,
    };
    const CPLErr write_result = dataset->GetRasterBand(1)->RasterIO(
        GF_Write, 0, 0, 4, 3, values.data(), 4, 3, GDT_UInt16, 0, 0, nullptr);
    if (write_result != CE_None) {
        std::cerr << "FAIL: could not write test raster values\n";
        GDALClose(dataset);
        return false;
    }

    GDALClose(dataset);
    return true;
}

bool CreateUnprojectedGeoTiff(const QString& file_path) {
    GDALAllRegister();
    QFile::remove(file_path);

    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    if (driver == nullptr) {
        return false;
    }

    GDALDataset* dataset = driver->Create(file_path.toUtf8().constData(), 1, 1, 1, GDT_Byte, nullptr);
    if (dataset == nullptr) {
        return false;
    }

    double geo_transform[6] = {0.0, 1.0, 0.0, 0.0, 0.0, -1.0};
    dataset->SetGeoTransform(geo_transform);
    GDALClose(dataset);
    return true;
}

}  // namespace

int main() {
    const QString file_path = TestRasterPath();
    if (!CreateTestGeoTiff(file_path)) {
        return 1;
    }

    sampling::RasterReader reader;
    const sampling::OperationResult result = reader.Open(file_path);
    bool ok = ExpectTrue(result.ok, result.message.toUtf8().constData());

    const sampling::RasterInfo& info = reader.info();
    ok = ExpectTrue(reader.IsOpen(), "reader should report an open dataset") && ok;
    ok = ExpectEqual(info.file_path, file_path, "file path should be preserved") && ok;
    ok = ExpectEqual(info.width, 4, "width should match dataset") && ok;
    ok = ExpectEqual(info.height, 3, "height should match dataset") && ok;
    ok = ExpectEqual(info.band_count, 1, "band count should match dataset") && ok;
    ok = ExpectEqual(info.data_type_name, QString("UInt16"), "data type name should come from GDAL") && ok;
    ok = ExpectTrue(info.has_geo_transform, "GeoTIFF should report geotransform") && ok;
    ok = ExpectNear(info.geo_transform[0], 100.0, "origin x should match geotransform") && ok;
    ok = ExpectNear(info.geo_transform[1], 10.0, "pixel width should match geotransform") && ok;
    ok = ExpectNear(info.geo_transform[5], -20.0, "pixel height should match geotransform") && ok;
    ok = ExpectNear(info.extent.min_x, 100.0, "extent min x should match transformed corners") && ok;
    ok = ExpectNear(info.extent.max_x, 146.0, "extent max x should match transformed corners") && ok;
    ok = ExpectNear(info.extent.min_y, 140.0, "extent min y should match transformed corners") && ok;
    ok = ExpectNear(info.extent.max_y, 204.0, "extent max y should match transformed corners") && ok;
    ok = ExpectTrue(!info.projection_wkt.isEmpty(), "projection WKT should be captured") && ok;

    const sampling::RasterDisplayData&
        display_data =
        reader.display_data();

    ok = ExpectTrue(
        !display_data.preview.isNull(),
        "raster preview should not be empty") &&
        ok;

    ok = ExpectTrue(
        display_data.preview.width() <= 2048 &&
        display_data.preview.height() <= 2048,
        "raster preview should be downsampled") &&
        ok;

    ok = ExpectTrue(
        display_data
        .image_to_map_transform
        .isInvertible(),
        "raster display transform should be invertible") &&
        ok;

    ok = ExpectTrue(
        display_data.extent.min_x <
        display_data.extent.max_x &&
        display_data.extent.min_y <
        display_data.extent.max_y,
        "raster display extent should be valid") &&
        ok;

    ok = ExpectTrue(
        !display_data.coordinate_system.isEmpty(),
        "raster display coordinate system should not be empty") &&
        ok;

    double map_x = 0.0;
    double map_y = 0.0;
    const sampling::OperationResult pixel_to_geo_result = reader.PixelToGeo(2.5, 1.5, &map_x, &map_y);
    ok = ExpectTrue(pixel_to_geo_result.ok, pixel_to_geo_result.message.toUtf8().constData()) && ok;
    ok = ExpectNear(map_x, 128.0, "pixel column should convert to map x") && ok;
    ok = ExpectNear(map_y, 172.5, "pixel row should convert to map y") && ok;

    double column = 0.0;
    double row = 0.0;
    const sampling::OperationResult geo_to_pixel_result = reader.GeoToPixel(map_x, map_y, &column, &row);
    ok = ExpectTrue(geo_to_pixel_result.ok, geo_to_pixel_result.message.toUtf8().constData()) && ok;
    ok = ExpectNear(column, 2.5, "map x should convert back to pixel column") && ok;
    ok = ExpectNear(row, 1.5, "map y should convert back to pixel row") && ok;

    int classified_label = -1;
    const sampling::OperationResult value_result = reader.GetValue(map_x, map_y, &classified_label);
    ok = ExpectTrue(value_result.ok, value_result.message.toUtf8().constData()) && ok;
    ok = ExpectEqual(classified_label, 23, "map coordinate should read the matching classification value") && ok;

    double outside_x = 0.0;
    double outside_y = 0.0;
    ok = ExpectTrue(reader.PixelToGeo(4.0, 1.5, &outside_x, &outside_y).ok,
                    "right raster boundary should convert to a map coordinate") && ok;
    const sampling::OperationResult outside_result = reader.GetValue(outside_x, outside_y, &classified_label);
    ok = ExpectTrue(!outside_result.ok && !outside_result.message.isEmpty(),
                    "coordinate on the right raster boundary should be rejected") && ok;
    ok = ExpectTrue(!reader.GetValue(map_x, map_y, nullptr).ok, "null value output should be rejected") && ok;

    reader.Close();
    ok = ExpectTrue(!reader.IsOpen(), "reader should close dataset") && ok;
    ok = ExpectTrue(!reader.GetValue(map_x, map_y, &classified_label).ok,
                    "value lookup on a closed reader should be rejected") && ok;

    const QString missing_path = file_path + ".missing";
    QFile::remove(missing_path);
    const sampling::OperationResult missing_result = reader.Open(missing_path);
    ok = ExpectTrue(!missing_result.ok && !missing_result.message.isEmpty(),
                    "missing raster should return an error") && ok;

    const QString unsupported_path = TestUnsupportedPath();
    QFile unsupported_file(unsupported_path);
    if (unsupported_file.open(QIODevice::WriteOnly)) {
        unsupported_file.write("not a raster");
        unsupported_file.close();
    } else {
        ok = ExpectTrue(false, "unsupported test file should be created") && ok;
    }
    const sampling::OperationResult unsupported_result = reader.Open(unsupported_path);
    ok = ExpectTrue(!unsupported_result.ok && !unsupported_result.message.isEmpty(),
                    "unsupported raster format should return an error") && ok;

    const QString unprojected_path = TestUnprojectedRasterPath();
    if (!CreateUnprojectedGeoTiff(unprojected_path)) {
        ok = ExpectTrue(false, "unprojected test raster should be created") && ok;
    } else {
        const sampling::OperationResult unprojected_result = reader.Open(unprojected_path);
        ok = ExpectTrue(!unprojected_result.ok && !unprojected_result.message.isEmpty(),
                        "raster without projection should return an error") && ok;
        ok = ExpectTrue(!reader.IsOpen(), "reader should close raster rejected for missing projection") && ok;
    }

    QFile::remove(file_path);
    QFile::remove(unsupported_path);
    QFile::remove(unprojected_path);
    return ok ? 0 : 1;
}
