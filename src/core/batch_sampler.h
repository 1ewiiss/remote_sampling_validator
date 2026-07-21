#ifndef SRC_CORE_BATCH_SAMPLER_H_
#define SRC_CORE_BATCH_SAMPLER_H_

#include <QString>
#include <QStringList>
#include <QVector>

#include "core_types.h"

namespace sampling {

class RasterReader;

enum class BatchTaskStatus {
    kQueued,
    kRunning,
    kCompleted,
    kFailed,
};

struct BatchSamplingTask {
    int task_id = 0;
    QString input_path;
    QString output_path;
    BatchTaskStatus status = BatchTaskStatus::kQueued;
    int progress = 0;
    int sample_count = 0;
    QString error_message;
};

class BatchSampler {
public:
    static OperationResult Run(
        const RasterReader* raster_reader,
        const QStringList& roi_paths,
        const QString& output_directory,
        SamplingMethod method,
        const SamplingParameters& parameters,
        QVector<BatchSamplingTask>* tasks);
};

}  // namespace sampling

#endif  // SRC_CORE_BATCH_SAMPLER_H_
