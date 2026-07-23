#ifndef SRC_CORE_BATCH_METADATA_READER_H_
#define SRC_CORE_BATCH_METADATA_READER_H_

#include <functional>

#include <QString>
#include <QStringList>
#include <QVector>

#include "batch_task.h"
#include "core_types.h"
#include "raster_reader.h"

namespace sampling {

struct BatchMetadataTask {
    int task_id = 0;
    QString input_path;
    QString output_path;
    BatchTaskStatus status = BatchTaskStatus::kQueued;
    int progress = 0;
    RasterInfo raster_info;
    QString error_message;
};

using BatchMetadataProgressCallback =
    std::function<void(const BatchMetadataTask&)>;

class BatchMetadataReader {
public:
    static OperationResult Run(
        const QStringList& raster_paths,
        const QString& output_csv_path,
        QVector<BatchMetadataTask>* tasks,
        const BatchMetadataProgressCallback& progress_callback = {});
};

}  // namespace sampling

#endif  // SRC_CORE_BATCH_METADATA_READER_H_
