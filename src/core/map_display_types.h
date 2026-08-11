#ifndef SRC_CORE_MAP_DISPLAY_TYPES_H_
#define SRC_CORE_MAP_DISPLAY_TYPES_H_

#include <QtCore/QMetaType>
#include <QtCore/QPointF>
#include <QtCore/QString>
#include <QtCore/QVector>
#include <QtGui/QImage>
#include <QtGui/QTransform>

namespace sampling {

/**
 * @brief Axis-aligned numeric extent in the owning layer's CRS units.
 *
 * Explicit minima and maxima avoid QRectF y/height conventions. A usable
 * extent has finite values with min_x < max_x and min_y < max_y.
 */
struct MapExtent {
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;
};

/**
 * @brief Polygon ring expressed in map coordinates.
 *
 * Points use the owning layer's CRS units. Consumers close the ring, so the
 * first point need not be repeated; at least three finite points are required.
 */
struct MapRing {
    QVector<QPointF> points;
};

/** @brief Polygon exterior plus zero or more holes in one common CRS. */
struct MapPolygon {
    MapRing exterior_ring;
    QVector<MapRing> interior_rings;
};

/**
 * @brief Raster preview value payload suitable for queued Qt delivery.
 *
 * The value owns its implicitly shared QImage data and contains no GDAL/OGR
 * handles. Do not mutate a shared instance concurrently across threads.
 */
struct RasterDisplayData {
    /** Colorized and, when needed, downsampled display image. */
    QImage preview;

    /** Numeric coverage in @c coordinate_system units. */
    MapExtent extent;

    /**
     * Transform from preview pixel coordinates to map coordinates. It must
     * match the preview dimensions, not the original raster dimensions.
     */
    QTransform image_to_map_transform;

    /** Human-readable CRS text for display only, never CRS comparison. */
    QString coordinate_system;
};

/**
 * @brief Owned display geometry for a study area in classification-map CRS.
 *
 * The payload contains copied Qt values and owns no OGR geometries. It may be
 * queued between threads, provided no thread mutates the same value concurrently.
 */
struct StudyAreaDisplayData {
    /** Polygons transformed to the classification-map CRS. */
    QVector<MapPolygon> polygons;

    /** Numeric polygon coverage in @c coordinate_system units. */
    MapExtent extent;

    /** Human-readable CRS text for display only, never CRS comparison. */
    QString coordinate_system;
};

}  // namespace sampling

Q_DECLARE_METATYPE(sampling::RasterDisplayData)
Q_DECLARE_METATYPE(sampling::StudyAreaDisplayData)

#endif  // SRC_CORE_MAP_DISPLAY_TYPES_H_
