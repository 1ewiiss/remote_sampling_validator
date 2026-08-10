#ifndef SRC_CORE_RASTER_READER_H_
#define SRC_CORE_RASTER_READER_H_

#include <array>

#include <gdal.h>
#include <QString>

#include "core_types.h"
#include "map_display_types.h"
#include "crs_service.h"

namespace sampling {

struct RasterExtent {
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;
};

struct RasterInfo {
    QString file_path;
    int width = 0;
    int height = 0;
    int band_count = 0;
    GDALDataType data_type = GDT_Unknown;
    QString data_type_name;
    QString projection_wkt;
    CrsInfo crs_info;
    std::array<double, 6> geo_transform = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    bool has_geo_transform = false;
    RasterExtent extent;
};

class RasterReader {
public:
    RasterReader() = default;
    ~RasterReader();

    RasterReader(const RasterReader&) = delete;
    RasterReader& operator=(const RasterReader&) = delete;
    RasterReader(RasterReader&& other) noexcept;
    RasterReader& operator=(RasterReader&& other) noexcept;

    OperationResult Open(const QString& file_path);
    void Close();

    OperationResult PixelToGeo(double column, double row, double* x, double* y) const;
    OperationResult GeoToPixel(double x, double y, double* column, double* row) const;
    OperationResult GetPixelValue(int column, int row, int* classified_label) const;
    OperationResult GetPixelValue(
        int column,
        int row,
        int* classified_label,
        bool* is_no_data) const;
    OperationResult GetValue(double x, double y, int* classified_label) const;

    bool IsOpen() const;
    const RasterInfo& info() const;
    const RasterDisplayData& display_data() const;

private:
    GDALDatasetH dataset_ = nullptr;
    RasterInfo info_;
    RasterDisplayData display_data_;
};

}  // namespace sampling

#endif  // SRC_CORE_RASTER_READER_H_
