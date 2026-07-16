#include "raster_reader.h"

#include <algorithm>
#include <array>
#include <cmath>

#include <cpl_conv.h>
#include <gdal_priv.h>

namespace sampling {
namespace {

std::array<double, 2> ApplyGeoTransform(const std::array<double, 6>& geo_transform, double first, double second) {
    return {
        geo_transform[0] + first * geo_transform[1] + second * geo_transform[2],
        geo_transform[3] + first * geo_transform[4] + second * geo_transform[5],
    };
}

RasterExtent CalculateExtent(const std::array<double, 6>& geo_transform, int width, int height) {
    const std::array<std::array<double, 2>, 4> corners = {
        ApplyGeoTransform(geo_transform, 0.0, 0.0),
        ApplyGeoTransform(geo_transform, static_cast<double>(width), 0.0),
        ApplyGeoTransform(geo_transform, 0.0, static_cast<double>(height)),
        ApplyGeoTransform(geo_transform, static_cast<double>(width), static_cast<double>(height)),
    };

    RasterExtent extent;
    extent.min_x = extent.max_x = corners[0][0];
    extent.min_y = extent.max_y = corners[0][1];

    for (const auto& corner : corners) {
        extent.min_x = std::min(extent.min_x, corner[0]);
        extent.max_x = std::max(extent.max_x, corner[0]);
        extent.min_y = std::min(extent.min_y, corner[1]);
        extent.max_y = std::max(extent.max_y, corner[1]);
    }

    return extent;
}

}  // namespace

RasterReader::~RasterReader() {
    Close();
}

OperationResult RasterReader::Open(const QString& file_path) {
    Close();

    GDALAllRegister();
    dataset_ = GDALOpenEx(file_path.toUtf8().constData(), GDAL_OF_RASTER | GDAL_OF_READONLY, nullptr, nullptr, nullptr);
    if (dataset_ == nullptr) {
        return OperationResult::Fail("Cannot open raster file: " + file_path);
    }

    GDALDataset* dataset = static_cast<GDALDataset*>(dataset_);
    RasterInfo next_info;
    next_info.file_path = file_path;
    next_info.width = dataset->GetRasterXSize();
    next_info.height = dataset->GetRasterYSize();
    next_info.band_count = dataset->GetRasterCount();

    if (next_info.width <= 0 || next_info.height <= 0) {
        Close();
        return OperationResult::Fail("Raster size is invalid: " + file_path);
    }

    if (next_info.band_count <= 0) {
        Close();
        return OperationResult::Fail("Raster has no bands: " + file_path);
    }

    GDALRasterBand* first_band = dataset->GetRasterBand(1);
    if (first_band == nullptr) {
        Close();
        return OperationResult::Fail("Cannot read first raster band: " + file_path);
    }

    next_info.data_type = first_band->GetRasterDataType();
    next_info.data_type_name = QString::fromUtf8(GDALGetDataTypeName(next_info.data_type));

    const char* projection = dataset->GetProjectionRef();
    if (projection != nullptr) {
        next_info.projection_wkt = QString::fromUtf8(projection);
    }
    if (next_info.projection_wkt.isEmpty()) {
        Close();
        return OperationResult::Fail("Raster has no projection: " + file_path);
    }

    double raw_geo_transform[6] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    if (dataset->GetGeoTransform(raw_geo_transform) == CE_None) {
        std::copy(std::begin(raw_geo_transform), std::end(raw_geo_transform), next_info.geo_transform.begin());
        next_info.has_geo_transform = true;
        next_info.extent = CalculateExtent(next_info.geo_transform, next_info.width, next_info.height);
    }

    info_ = next_info;
    return OperationResult::Ok("Raster opened successfully");
}

void RasterReader::Close() {
    if (dataset_ != nullptr) {
        GDALClose(dataset_);
        dataset_ = nullptr;
    }
    info_ = RasterInfo();
}

OperationResult RasterReader::PixelToGeo(double column, double row, double* x, double* y) const {
    if (dataset_ == nullptr) {
        return OperationResult::Fail("Raster is not open");
    }
    if (!info_.has_geo_transform) {
        return OperationResult::Fail("Raster has no geotransform");
    }
    if (x == nullptr || y == nullptr) {
        return OperationResult::Fail("Coordinate output is null");
    }

    const std::array<double, 2> coordinate = ApplyGeoTransform(info_.geo_transform, column, row);
    *x = coordinate[0];
    *y = coordinate[1];
    return OperationResult::Ok();
}

OperationResult RasterReader::GeoToPixel(double x, double y, double* column, double* row) const {
    if (dataset_ == nullptr) {
        return OperationResult::Fail("Raster is not open");
    }
    if (!info_.has_geo_transform) {
        return OperationResult::Fail("Raster has no geotransform");
    }
    if (column == nullptr || row == nullptr) {
        return OperationResult::Fail("Pixel coordinate output is null");
    }

    std::array<double, 6> inverse_geo_transform;
    if (!GDALInvGeoTransform(info_.geo_transform.data(), inverse_geo_transform.data())) {
        return OperationResult::Fail("Raster geotransform is not invertible");
    }

    const std::array<double, 2> pixel = ApplyGeoTransform(inverse_geo_transform, x, y);
    *column = pixel[0];
    *row = pixel[1];
    return OperationResult::Ok();
}

OperationResult RasterReader::GetValue(double x, double y, int* classified_label) const {
    if (dataset_ == nullptr) {
        return OperationResult::Fail("Raster is not open");
    }
    if (classified_label == nullptr) {
        return OperationResult::Fail("Classification value output is null");
    }

    double column = 0.0;
    double row = 0.0;
    const OperationResult coordinate_result = GeoToPixel(x, y, &column, &row);
    if (!coordinate_result.ok) {
        return coordinate_result;
    }
    if (!std::isfinite(column) || !std::isfinite(row)) {
        return OperationResult::Fail("Coordinate is not finite");
    }

    const int pixel_column = static_cast<int>(std::floor(column));
    const int pixel_row = static_cast<int>(std::floor(row));
    if (pixel_column < 0 || pixel_column >= info_.width || pixel_row < 0 || pixel_row >= info_.height) {
        return OperationResult::Fail("Coordinate is outside raster extent");
    }

    GDALDataset* dataset = static_cast<GDALDataset*>(dataset_);
    GDALRasterBand* first_band = dataset->GetRasterBand(1);
    if (first_band == nullptr) {
        return OperationResult::Fail("Cannot read first raster band");
    }

    int value = 0;
    const CPLErr read_result = first_band->RasterIO(
        GF_Read, pixel_column, pixel_row, 1, 1, &value, 1, 1, GDT_Int32, 0, 0, nullptr);
    if (read_result != CE_None) {
        return OperationResult::Fail("Cannot read raster value at coordinate");
    }

    *classified_label = value;
    return OperationResult::Ok();
}

bool RasterReader::IsOpen() const {
    return dataset_ != nullptr;
}

const RasterInfo& RasterReader::info() const {
    return info_;
}

}  // namespace sampling
