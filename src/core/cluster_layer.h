#ifndef SRC_CORE_CLUSTER_LAYER_H_
#define SRC_CORE_CLUSTER_LAYER_H_

#include <vector>
#include <cstddef>
#include <map>

#include <ogrsf_frmts.h>

#include <QString>
#include <QStringList>

#include "core_types.h"

namespace sampling {

class VectorReader;

/** @brief Axis-aligned cluster bounds in the layer's target CRS units. */
struct ClusterExtent {
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;
};

/**
 * @brief Transactionally loaded polygon clusters with owned OGR geometry clones.
 *
 * The instance owns every geometry returned by OGRGeometry::clone() and destroys
 * it with OGRGeometryFactory. No geometry pointer is transferred to callers.
 */
class ClusterLayer {
public:
    /** @brief Creates an empty, closed layer. */
    ClusterLayer() = default;

    /**
     * @brief Destroys all owned OGR geometry clones.
     * @thread_safety Destroy on the same thread that opened and used the layer.
     */
    ~ClusterLayer();

    /** @brief Disabled because the layer uniquely owns OGR geometry clones. */
    ClusterLayer(const ClusterLayer&) = delete;

    /** @brief Disabled because the layer uniquely owns OGR geometry clones. */
    ClusterLayer& operator=(const ClusterLayer&) = delete;

    /**
     * @brief Loads polygon features and groups them by a required cluster ID.
     * @param file_path GDAL-readable vector dataset; the first layer is used.
     * @param id_field Nonempty attribute whose trimmed text identifies clusters.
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
     * @brief Returns the number of distinct cluster IDs.
     * @return Zero for a closed layer, otherwise the distinct cluster count.
     * @thread_safety Do not call concurrently with Open() or Close().
     */
    int ClusterCount() const;

    /**
     * @brief Copies distinct cluster IDs in their first-feature order.
     * @return An empty list for a closed layer.
     * @thread_safety Do not call concurrently with Open() or Close().
     */
    QStringList ClusterIds() const;

    /**
     * @brief Tests whether a point lies inside or on any polygon of one cluster.
     * @param cluster_id Exact, case-sensitive cluster identifier.
     * @param x X coordinate in the layer's target CRS units.
     * @param y Y coordinate in the layer's target CRS units.
     * @return False for nonfinite coordinates, unknown IDs, or points outside.
     * @thread_safety Reads owned OGR geometry synchronously; do not mutate the
     *                layer concurrently.
     */
    bool Contains(const QString& cluster_id, double x, double y) const;

    /**
     * @brief Tests whether any polygon of one cluster intersects the study area.
     * @param cluster_id Exact, case-sensitive cluster identifier.
     * @param roi_reader Non-owning open ROI in the same CRS; ownership remains
     *        with the caller for the duration of the call.
     * @return False for an invalid reader or unknown ID; otherwise intersection.
     * @thread_safety Both GDAL-backed objects must remain on the calling thread
     *                and must not be accessed concurrently.
     */
    bool Intersects(
        const QString& cluster_id,
        const VectorReader* roi_reader) const;

    /**
     * @brief Looks up the aggregate bounds of every polygon with one cluster ID.
     * @param cluster_id Exact, case-sensitive cluster identifier.
     * @param extent Receives target-CRS bounds only on success; must be non-null.
     * @return Failure for a null output or unknown ID, with @p extent unchanged.
     * @thread_safety Do not call concurrently with Open() or Close().
     */
    OperationResult GetExtent(
        const QString& cluster_id,
        ClusterExtent* extent) const;

    /**
     * @brief Reports whether at least one cluster is loaded.
     * @return True exactly when the layer owns one or more cluster groups.
     * @thread_safety Do not call concurrently with Open() or Close().
     */
    bool IsOpen() const;

    /**
     * @brief Destroys all owned OGR geometry clones and returns to the empty state.
     * @thread_safety Call on the layer-owning thread with no concurrent readers.
     */
    void Close();

private:
    struct Cluster {
        QString id;
        std::vector<OGRGeometry*> geometries;
        ClusterExtent extent;
    };

    /**
     * @brief Destroys each owned OGR clone and clears the supplied container.
     * @param clusters Non-null internal container whose geometry pointers were
     *        created by OGRGeometry::clone().
     * @thread_safety Call only from the owning layer thread.
     */
    static void DestroyClusters(std::vector<Cluster>* clusters);

    std::vector<Cluster> clusters_;
    std::map<QString, std::size_t> cluster_indexes_;
};

}  // namespace sampling

#endif  // SRC_CORE_CLUSTER_LAYER_H_
