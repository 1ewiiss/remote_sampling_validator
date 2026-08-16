#ifndef SRC_CORE_VECTOR_READER_H_
#define SRC_CORE_VECTOR_READER_H_

#include <memory>
#include <vector>
#include <cstdint>

#include <ogrsf_frmts.h>

#include <QString>
#include <QStringList>
#include <QVector>

#include "core_types.h"
#include "map_display_types.h"

namespace sampling {

struct RasterInfo;

struct VectorExtent {
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;
};

struct RoiInfo {
    QString file_path;
    QString layer_name;
    int feature_count = 0;
    QString projection_wkt;
    VectorExtent extent;
};

/**
 * @brief Byte mask aligned to a raster grid for O(1) point containment tests.
 */
struct PixelMask {
    int column_offset = 0;
    int row_offset = 0;
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> data;

    bool IsInside(int column, int row) const {
        const int local_column = column - column_offset;
        const int local_row = row - row_offset;
        if (local_column < 0 || local_column >= width
            || local_row < 0 || local_row >= height) {
            return false;
        }
        return data[static_cast<std::size_t>(local_row)
                    * static_cast<std::size_t>(width)
                    + static_cast<std::size_t>(local_column)] != 0;
    }
};

/**
 * @brief Unique owner of normalized ROI geometry and its spatial metadata.
 *
 * Loaded OGR geometries are cloned and owned by this reader. Query coordinates
 * and caller-owned geometries must use the target CRS selected by OpenRoi().
 * Move operations transfer all handles; concurrent access is unsupported.
 */
class VectorReader {
public:
    /**
     * @brief Creates an instance with an empty, valid initial state.
     */
    VectorReader();
    /**
     * @brief Releases resources owned by this instance.
     */
    ~VectorReader();

    /**
     * @brief Creates an instance with an empty, valid initial state.
     */
    VectorReader(const VectorReader&) = delete;
    /**
     * @brief Transfers or disables assignment according to the declared ownership contract.
     */
    VectorReader& operator=(const VectorReader&) = delete;
    /**
     * @brief Creates an instance with an empty, valid initial state.
     */
    VectorReader(VectorReader&& other) noexcept;
    /**
     * @brief Transfers or disables assignment according to the declared ownership contract.
     */
    VectorReader& operator=(VectorReader&& other) noexcept;

    /**
     * @brief Opens roi and commits the new resource state only on success.
     */
    OperationResult OpenRoi(const QString& file_path, const QString& target_projection_wkt = QString());
    /**
     * @brief Reads samples without transferring ownership of caller inputs.
     */
    OperationResult ReadSamples(
        const QString& file_path,
        QVector<Sample>* samples,
        const QString& target_projection_wkt = QString()) const;
    /**
     * @brief Reads field names without transferring ownership of caller inputs.
     */
    static OperationResult ReadFieldNames(
        const QString& file_path,
        QStringList* field_names);
    /**
     * @brief Tests a finite target-CRS point against the indexed owned geometries.
     */
    bool Contains(double x, double y) const;
    /**
     * @brief Rasterizes owned geometries into a byte mask aligned with a raster grid.
     */
    OperationResult BuildPixelMask(
        const RasterInfo& raster_info,
        PixelMask* mask) const;
    /**
     * @brief Tests a caller-owned geometry against the indexed owned geometries.
     */
    bool Intersects(const OGRGeometry* geometry) const;
    /** @brief Resets the exact-geometry query counter used for diagnostics. */
    void ResetExactGeometryChecks() const;
    /** @brief Returns exact geometry checks performed since the last reset. */
    qint64 ExactGeometryChecks() const;
    /**
     * @brief Closes owned resources and resets the object to its empty state.
     */
    void Close();

    /**
     * @brief Reports whether is open is currently true.
     */
    bool IsOpen() const;
    /**
     * @brief Provides the info interface contract.
     */
    const RoiInfo& info() const;
    /**
     * @brief Displays requested state without changing persisted data.
     */
    const StudyAreaDisplayData& display_data() const;

private:
    struct SpatialIndex;

    std::vector<OGRGeometry*> geometries_;
    std::unique_ptr<SpatialIndex> spatial_index_;
    mutable qint64 exact_geometry_checks_ = 0;
    RoiInfo info_;
    StudyAreaDisplayData display_data_;
};

}  // namespace sampling

#endif  // SRC_CORE_VECTOR_READER_H_
