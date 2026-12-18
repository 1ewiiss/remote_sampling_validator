#ifndef SRC_CORE_BATCH_SAMPLER_H_
#define SRC_CORE_BATCH_SAMPLER_H_

#include <functional>

#include <QString>
#include <QStringList>
#include <QVector>

#include "core_types.h"
#include "batch_job.h"
#include "batch_task.h"

namespace sampling {

class RasterReader;

struct BatchSamplingTask {
    int task_id = 0;
    QString input_path;
    QString output_path;
    BatchTaskStatus status = BatchTaskStatus::kQueued;
    int progress = 0;
    int sample_count = 0;
    QString error_message;
};

using BatchSamplingProgressCallback =
    std::function<void(const BatchSamplingTask&)>;

class BatchSampler {
public:
    static OperationResult Run(
        const RasterReader* raster_reader,
        const QStringList& roi_paths,
        const QString& output_directory,
        SamplingMethod method,
        const SamplingParameters& parameters,
        QVector<BatchSamplingTask>* tasks,
        const BatchSamplingProgressCallback& progress_callback = {});

    // Cancellable overload used by the bounded runner. The legacy overload
    // above remains source-compatible and supplies a fresh uncancelled token.
    /**
     * @brief Executes the complete operation and reports cancellation and progress to the caller.
     */
    static OperationResult Run(
        const RasterReader* raster_reader,
        const QStringList& roi_paths,
        const QString& output_directory,
        SamplingMethod method,
        const SamplingParameters& parameters,
        QVector<BatchSamplingTask>* tasks,
        const BatchCancellationToken& cancellation,
        const BatchSamplingProgressCallback& progress_callback,
        const QStringList& approved_outputs = {});
};

}  // namespace sampling

#endif  // SRC_CORE_BATCH_SAMPLER_H_
