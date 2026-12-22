#ifndef SRC_CORE_RASTER_READER_H_
#define SRC_CORE_RASTER_READER_H_

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

#include <gdal.h>
#include <QColor>
#include <QMap>
#include <QString>
#include <QStringList>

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
    QStringList warnings;
};

// Controls optional work performed while opening a raster. Interactive
// callers keep the preview by default; batch inspection can skip all pixel
// reads while still receiving complete geospatial metadata in RasterInfo.
struct RasterOpenOptions {
    bool build_preview = true;
};

/**
 * @brief Unique owner of a GDAL raster dataset and its derived display data.
 *
 * Map coordinates use the raster CRS and pixel coordinates may be fractional.
 * The GDAL handle and returned references stay owned by this instance. Move
 * operations transfer that ownership; all access must remain on one worker
 * thread unless the caller provides external synchronization.
 */
class RasterReader {
public:
    /**
     * @brief Disables copying because the GDAL dataset handle has one owner.
     */
    RasterReader() = default;
    /**
     * @brief Releases resources owned by this instance.
     */
    ~RasterReader();

    /**
     * @brief Transfers the GDAL handle and cached metadata from @p other.
     */
    RasterReader(const RasterReader&) = delete;
    /**
     * @brief Releases current state, then transfers ownership from @p other.
     */
    RasterReader& operator=(const RasterReader&) = delete;
    /**
     * @brief Creates an instance with an empty, valid initial state.
     */
    RasterReader(RasterReader&& other) noexcept;
    /**
     * @brief Transfers or disables assignment according to the declared ownership contract.
     */
    RasterReader& operator=(RasterReader&& other) noexcept;

    /**
     * @brief Opens a GDAL raster and optionally builds a bounded display preview.
     * @return Success after atomically replacing reader state; on failure the
     *         reader is closed and no GDAL handle escapes.
     */
    OperationResult Open(
        const QString& file_path,
        const RasterOpenOptions& options = {});
    /**
     * @brief Closes owned resources and resets the object to its empty state.
     */
    void Close();

    /**
     * @brief Converts fractional pixel coordinates to map coordinates in the raster CRS.
     */
    OperationResult PixelToGeo(double column, double row, double* x, double* y) const;
    /**
     * @brief Converts finite raster-CRS coordinates to fractional pixel coordinates.
     */
    OperationResult GeoToPixel(double x, double y, double* column, double* row) const;
    /**
     * @brief Reads a classified pixel and writes its label on success.
     * @return Failure for an invalid pixel or NoData.
     */
    OperationResult GetPixelValue(int column, int row, int* classified_label) const;
    /**
     * @brief Reads a classified pixel and reports missing or masked values.
     */
    OperationResult GetPixelValue(
        int column,
        int row,
        int* classified_label,
        bool* is_no_data) const;
    /**
     * @brief Reads one complete first-band row and reports NoData per pixel.
     * @param row Zero-based raster row.
     * @param classified_labels Receives exactly raster width integer labels on success.
     * @param is_no_data Receives one byte per label, nonzero exactly for NoData.
     */
    OperationResult ReadRow(
        int row,
        std::vector<int>* classified_labels,
        std::vector<std::uint8_t>* is_no_data) const;
    /**
     * @brief Reads a row window, validating only pixels selected by @p included.
     * @param included Optional mask of @p count bytes, with zero for excluded pixels.
     * @param classified_labels Receives window-relative labels on success.
     * @param is_no_data Receives one byte per label, nonzero for NoData or excluded pixels.
     */
    OperationResult ReadRowWindow(
        int column, int row, int count, const std::uint8_t* included,
        std::vector<int>* classified_labels, std::vector<std::uint8_t>* is_no_data) const;
    /**
     * @brief Counts valid integer class codes over the complete first band.
     *
     * The scan uses the same mask, NoData and signed 32-bit integer rules as
     * value reads. @p class_counts is replaced only when the scan succeeds;
     * on failure its previous value is left untouched.
     */
    OperationResult CollectClassCounts(QMap<int, qint64>* class_counts,
        int max_classes = 0, const std::atomic_bool* cancelled = nullptr) const;
    /**
     * @brief Returns the embedded color table as an exact code-to-color map.
     *
     * Palette entry indices are the raster's integer class codes. An absent
     * color table produces an empty map.
     */
    QMap<int, QColor> EmbeddedClassColors() const;
    /**
     * @brief Recolors the current preview from the first band's class codes.
     *
     * The first band and its validity mask are read only at the existing
     * preview dimensions. Valid integer codes are looked up directly in
     * @p palette; missing or invalid pixels are transparent. No grayscale
     * stretch or interpolation is applied. The preview's extent,
     * pixel-to-map transform and coordinate-system text are preserved.
     * On failure the previous preview is left untouched.
     */
    OperationResult ApplyClassPalette(const QMap<int, QColor>& palette);
    /** @brief Resets the diagnostic count of RasterIO calls made by value reads. */
    void ResetReadOperationCount() const;
    /** @brief Returns RasterIO calls made by value reads since the last reset. */
    long long ReadOperationCount() const;
    /**
     * @brief Reads the classified value at a finite raster-CRS coordinate.
     */
    OperationResult GetValue(double x, double y, int* classified_label) const;

    /**
     * @brief Reports whether this instance currently owns an open dataset.
     */
    bool IsOpen() const;
    /**
     * @brief Returns metadata owned by this reader until move, Close(), or Open().
     */
    const RasterInfo& info() const;
    /**
     * @brief Returns preview data owned by this reader until state replacement.
     */
    const RasterDisplayData& display_data() const;

private:
    GDALDatasetH dataset_ = nullptr;
    GDALRasterBandH first_band_ = nullptr;
    OperationResult ReadClassifiedSpan(
        int column, int row, int count, const std::uint8_t* included,
        int* labels, std::uint8_t* mask) const;
    mutable long long read_operation_count_ = 0;
    RasterInfo info_;
    RasterDisplayData display_data_;
};

}  // namespace sampling

#endif  // SRC_CORE_RASTER_READER_H_
