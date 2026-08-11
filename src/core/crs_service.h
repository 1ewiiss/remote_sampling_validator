#ifndef SRC_CORE_CRS_SERVICE_H_
#define SRC_CORE_CRS_SERVICE_H_

#include <QString>
#include <QStringList>
#include <QPointF>
#include <QVector>

#include "core_types.h"
#include "map_display_types.h"

namespace sampling {

    enum class CrsRelation {
        kNotCompared,
        kExact,
        kSameDatumDifferentProjection,
        kConvertible,
        kMissing,
        kInvalid,
        kNotConvertible,
    };

    enum class CrsDatasetType {
        kAuto,
        kRaster,
        kVector,
    };

    enum class RasterResampling {
        kNearest,
        kBilinear,
        kCubic,
    };

    enum class RasterContentType {
        kClassification,
        kContinuous,
    };

    struct CrsInfo {
        bool has_crs = false;
        bool is_parseable = false;

        QString name;
        QString authority;
        QString code;

        bool is_geographic = false;
        bool is_projected = false;

        QString datum;
        QString ellipsoid;

        QString unit_name;
        double unit_to_si_factor = 0.0;

        QString axis_order;
        QString normalized_wkt;
    };

    struct CrsValidationResult {
        CrsInfo source;
        CrsInfo target;

        CrsRelation relation = CrsRelation::kNotCompared;

        bool is_same = false;
        bool has_same_geographic_datum = false;
        bool can_transform = false;

        bool extent_checked = false;
        bool extent_is_reasonable = false;
        bool intersects_target = false;
        MapExtent transformed_extent;

        QStringList warnings;
        QStringList errors;

        bool IsUsable() const {
            return errors.isEmpty() &&
                source.has_crs &&
                source.is_parseable &&
                (relation == CrsRelation::kNotCompared ||
                    relation == CrsRelation::kExact ||
                    relation == CrsRelation::kSameDatumDifferentProjection ||
                    relation == CrsRelation::kConvertible);
        }
    };

    /**
     * @brief Normalizes, compares, validates, and converts supported CRS data.
     *
     * Definitions may be EPSG identifiers, WKT, or other GDAL/PROJ user input.
     * Point transformations force traditional GIS axis order (x/easting or
     * longitude first). File conversions are synchronous and must run on a
     * worker thread when invoked by the UI; output paths are published only
     * after GDAL reports a valid result.
     */
    class CrsService {
    public:
        /**
         * @brief Parses definition without changing external state.
         */
        static CrsInfo ParseDefinition(
            const QString& definition);

        /**
         * @brief Compares requested state after normalizing supported CRS definitions.
         */
        static CrsValidationResult Compare(
            const QString& source_definition,
            const QString& target_definition);

        /**
         * @brief Validates dataset without publishing partial output on failure.
         */
        static CrsValidationResult ValidateDataset(
            const QString& file_path,
            const QString& target_definition,
            const MapExtent& target_extent,
            bool has_target_extent,
            const QString& explicit_source_definition = QString(),
            CrsDatasetType dataset_type = CrsDatasetType::kAuto);

        /**
         * @brief Transforms points using traditional GIS axis order.
         */
        static OperationResult TransformPoints(
            const QString& source_definition,
            const QString& target_definition,
            QVector<QPointF>* points);

        /**
         * @brief Converts vector file using validated CRS and output settings.
         */
        static OperationResult ConvertVectorFile(
            const QString& source_path,
            const QString& output_path,
            const QString& target_definition);

        /**
         * @brief Converts raster file using validated CRS and output settings.
         */
        static OperationResult ConvertRasterFile(
            const QString& source_path,
            const QString& output_path,
            const QString& target_definition,
            RasterContentType content_type,
            RasterResampling resampling);

        /**
         * @brief Returns the stable display text for a CRS relationship state.
         */
        static QString RelationToString(
            CrsRelation relation);

        /**
         * @brief Builds a WGS84 UTM EPSG definition for a valid zone and hemisphere.
         */
        static QString Wgs84UtmDefinition(
            int zone,
            bool north);
    };

}  // namespace sampling

#endif  // SRC_CORE_CRS_SERVICE_H_
