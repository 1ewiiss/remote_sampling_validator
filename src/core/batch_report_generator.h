#ifndef SRC_CORE_BATCH_REPORT_GENERATOR_H_
#define SRC_CORE_BATCH_REPORT_GENERATOR_H_

#include <functional>

#include <QString>
#include <QStringList>
#include <QVector>

#include "batch_task.h"
#include "batch_job.h"
#include "core_types.h"

namespace sampling {

struct BatchReportTask {
    int task_id = 0;
    QString input_path;
    QString output_path;
    BatchTaskStatus status = BatchTaskStatus::kQueued;
    int progress = 0;
    int total_samples = 0;
    int confirmed_samples = 0;
    QString error_message;
    QString exclusion_summary;
};

using BatchReportProgressCallback =
    std::function<void(const BatchReportTask&)>;

class BatchReportGenerator {
public:
    static OperationResult Run(
        const QStringList& sample_csv_paths,
        const QString& output_directory,
        QVector<BatchReportTask>* tasks,
        const BatchReportProgressCallback& progress_callback = {});

    // Cancellable overload used by BatchJobRunner. Existing callers retain
    // the original overload and behavior.
    /**
     * @brief Executes the complete operation and reports cancellation and progress to the caller.
     */
    static OperationResult Run(
        const QStringList& sample_csv_paths,
        const QString& output_directory,
        QVector<BatchReportTask>* tasks,
        const BatchCancellationToken& cancellation,
        const BatchReportProgressCallback& progress_callback,
        const QStringList& approved_outputs = {});
};

}  // namespace sampling

#endif  // SRC_CORE_BATCH_REPORT_GENERATOR_H_
