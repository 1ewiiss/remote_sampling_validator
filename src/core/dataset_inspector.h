#ifndef SRC_CORE_DATASET_INSPECTOR_H_
#define SRC_CORE_DATASET_INSPECTOR_H_

#include <QString>
#include <QStringList>
#include <QVector>

#include "batch_job.h"
#include "core_types.h"
#include "crs_service.h"
#include "map_display_types.h"

namespace sampling {

// Describes dataset metadata needed for batch preflight without retaining an
// open GDAL handle or materializing raster pixels, features, or CSV rows.
struct DatasetInfo {
    BatchDatasetType type = BatchDatasetType::kRaster;
    QString driver_name;
    QStringList layer_names;
    int raster_width = 0;
    int raster_height = 0;
    int band_count = 0;
    // A negative value means the bounded inspection could not determine the
    // complete feature or row count.
    qint64 feature_or_row_count = 0;
    MapExtent extent;
    bool has_extent = false;
    CrsInfo crs;
    QStringList warnings;
};

class DatasetInspector {
public:
    // Inspects one supported dataset. CSV inputs require an explicit CRS and
    // only a bounded prefix is parsed for structural and coordinate validity.
    /**
     * @brief Inspects requested state metadata without loading display previews.
     */
    static OperationResult Inspect(
        const QString& path,
        const QString& explicit_csv_crs,
        DatasetInfo* output);

    // Check the complete submission before starting any writer. Collect the
    // exact existing files for confirmation, or enforce previous approval.
    static OperationResult ValidateBatchPaths(
        const QVector<BatchJobRequest>& requests,
        QStringList* existing = nullptr,
        const QStringList& other_inputs = {});

    // Validates paths, operation-specific requirements, CRS definitions and
    // a conservative output free-space floor before a job is dispatched.
    /**
     * @brief Validates request without publishing partial output on failure.
     */
    static OperationResult ValidateRequest(
        const BatchJobRequest& request,
        QStringList* warnings);
};

}  // namespace sampling

#endif  // SRC_CORE_DATASET_INSPECTOR_H_
