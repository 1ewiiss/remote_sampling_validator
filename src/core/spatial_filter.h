#ifndef SRC_CORE_SPATIAL_FILTER_H_
#define SRC_CORE_SPATIAL_FILTER_H_

#include <memory>

#include <QString>

#include "core_types.h"

namespace sampling {

// Owns transformed study-area polygons and an immutable envelope index for
// repeated point-in-polygon tests from batch worker threads.
/**
 * @brief Immutable indexed study-area geometry used by batch processors.
 *
 * Open clones source geometries, transforms them to the requested CRS using
 * traditional GIS axis order, and builds an owned envelope index. Contains is
 * read-only after construction; moved-from instances are empty.
 */
class SpatialFilter {
public:
    /**
     * @brief Creates an instance with an empty, valid initial state.
     */
    SpatialFilter();
    /**
     * @brief Releases resources owned by this instance.
     */
    ~SpatialFilter();

    /**
     * @brief Creates an instance with an empty, valid initial state.
     */
    SpatialFilter(const SpatialFilter&) = delete;
    /**
     * @brief Transfers or disables assignment according to the declared ownership contract.
     */
    SpatialFilter& operator=(const SpatialFilter&) = delete;
    /**
     * @brief Creates an instance with an empty, valid initial state.
     */
    SpatialFilter(SpatialFilter&& other) noexcept;
    /**
     * @brief Transfers or disables assignment according to the declared ownership contract.
     */
    SpatialFilter& operator=(SpatialFilter&& other) noexcept;

    // Opens every polygon layer, transforms cloned geometries to target_crs,
    // repairs invalid polygons, and builds the envelope index transactionally.
    /**
     * @brief Opens requested state and commits the new resource state only on success.
     */
    static OperationResult Open(
        const QString& vector_path,
        const QString& target_crs,
        SpatialFilter* output);

    // Returns true for points inside or on the boundary of any study polygon.
    /**
     * @brief Tests a finite target-CRS point against the indexed owned geometries.
     */
    bool Contains(double x, double y) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace sampling

#endif  // SRC_CORE_SPATIAL_FILTER_H_
