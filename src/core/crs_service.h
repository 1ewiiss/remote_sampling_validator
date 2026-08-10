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

    class CrsService {
    public:
        static CrsInfo ParseDefinition(
            const QString& definition);

        static CrsValidationResult Compare(
            const QString& source_definition,
            const QString& target_definition);

        static CrsValidationResult ValidateDataset(
            const QString& file_path,
            const QString& target_definition,
            const MapExtent& target_extent,
            bool has_target_extent,
            const QString& explicit_source_definition = QString(),
            CrsDatasetType dataset_type = CrsDatasetType::kAuto);

        static OperationResult TransformPoints(
            const QString& source_definition,
            const QString& target_definition,
            QVector<QPointF>* points);

        static OperationResult ConvertVectorFile(
            const QString& source_path,
            const QString& output_path,
            const QString& target_definition);

        static OperationResult ConvertRasterFile(
            const QString& source_path,
            const QString& output_path,
            const QString& target_definition,
            RasterContentType content_type,
            RasterResampling resampling);

        static QString RelationToString(
            CrsRelation relation);

        static QString Wgs84UtmDefinition(
            int zone,
            bool north);
    };

}  // namespace sampling

#endif  // SRC_CORE_CRS_SERVICE_H_
