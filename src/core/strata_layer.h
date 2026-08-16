#ifndef SRC_CORE_STRATA_LAYER_H_
#define SRC_CORE_STRATA_LAYER_H_

#include <memory>
#include <vector>

#include <ogrsf_frmts.h>

#include <QString>

#include "core_types.h"

namespace sampling {

/**
 * @brief Transactionally loaded strata with uniquely owned OGR geometry clones.
 *
 * Each feature retains its own trimmed ID and cloned polygon. The instance owns
 * all clones and never transfers raw OGR geometry ownership to callers.
 */
class StrataLayer {
public:
    /** @brief Creates an empty, closed layer. */
    StrataLayer();

    /**
     * @brief Destroys all owned OGR geometry clones.
     * @thread_safety Destroy on the same thread that opened and used the layer.
     */
    ~StrataLayer();

    /** @brief Disabled because the layer uniquely owns OGR geometry clones. */
    StrataLayer(const StrataLayer&) = delete;

    /** @brief Disabled because the layer uniquely owns OGR geometry clones. */
    StrataLayer& operator=(const StrataLayer&) = delete;

    /**
     * @brief Loads polygon features and their required stratum IDs.
     * @param file_path GDAL-readable vector dataset; the first layer is used.
     * @param id_field Nonempty attribute whose trimmed text identifies a stratum.
     * @param target_projection_wkt Optional EPSG/WKT target CRS. When nonempty,
     *        source CRS metadata is required and clones are transformed to it.
     * @return Success after at least one polygon is loaded. Existing geometry is
     *         replaced only on success and remains unchanged on any failure.
     * @thread_safety Performs GDAL/OGR work synchronously and is not safe for
     *                concurrent access to the same instance.
     */
    OperationResult Open(
        const QString& file_path,
        const QString& id_field,
        const QString& target_projection_wkt);

    /**
     * @brief Finds the first loaded polygon containing or touching a point.
     * @param x X coordinate in the layer's target CRS units.
     * @param y Y coordinate in the layer's target CRS units.
     * @return The feature's exact stratum ID, or an empty string for nonfinite
     *         coordinates or a point outside every stratum.
     * @thread_safety Reads owned OGR geometry synchronously; do not mutate the
     *                layer concurrently.
     */
    QString FindStratumId(double x, double y) const;
    /** @brief Resets the exact polygon-test counter used for diagnostics. */
    void ResetExactGeometryChecks() const;
    /** @brief Returns exact polygon tests performed since the last reset. */
    qint64 ExactGeometryChecks() const;

    /**
     * @brief Reports whether at least one stratum feature is loaded.
     * @return True exactly when the layer owns one or more geometry clones.
     * @thread_safety Do not call concurrently with Open() or Close().
     */
    bool IsOpen() const;

    /**
     * @brief Destroys all owned OGR geometry clones and returns to the empty state.
     * @thread_safety Call on the layer-owning thread with no concurrent readers.
     */
    void Close();

private:
    struct SpatialIndex;

    struct Stratum {
        QString id;
        OGRGeometry* geometry = nullptr;
    };

    /**
     * @brief Destroys each owned OGR clone and clears the supplied container.
     * @param strata Non-null internal container whose geometry pointers were
     *        created by OGRGeometry::clone().
     * @thread_safety Call only from the owning layer thread.
     */
    static void DestroyStrata(std::vector<Stratum>* strata);

    std::vector<Stratum> strata_;
    std::unique_ptr<SpatialIndex> spatial_index_;
    mutable qint64 exact_geometry_checks_ = 0;
};

}  // namespace sampling

#endif  // SRC_CORE_STRATA_LAYER_H_
