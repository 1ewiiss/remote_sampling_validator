#ifndef SRC_CORE_BATCH_JOB_H_
#define SRC_CORE_BATCH_JOB_H_

#include <atomic>
#include <memory>

#include <QMetaType>
#include <QString>
#include <QStringList>

#include "core_types.h"
#include "crs_service.h"

namespace sampling {

// Identifies the processing stage represented by a batch job request.
enum class BatchOperation {
    kImport,
    kClip,
    kReproject,
    kProcess,
    kSample,
    kAccuracyReport,
};

// Describes the storage model of the request's primary input dataset.
enum class BatchDatasetType {
    kRaster,
    kVector,
    kCsv,
};

// Tracks the lifecycle of a batch job from admission through a terminal state.
enum class BatchJobStatus {
    kQueued,
    kRunning,
    kCompleted,
    kFailed,
    kCancelled,
};

// Selects whether clipping is disabled or uses shared/per-input study areas.
enum class BatchClipMode {
    kNone,
    kSharedStudyArea,
    kMatchedStudyArea,
};

// Contains all common inputs needed to enqueue one GIS batch operation. Fields
// not used by the selected operation remain at their conservative defaults.
struct BatchJobRequest {
    int id = 0;
    BatchOperation operation = BatchOperation::kImport;
    BatchDatasetType dataset_type = BatchDatasetType::kRaster;
    QString input_path;
    QString output_path;
    QString study_area_path;
    QString source_crs;
    QString target_crs;
    BatchClipMode clip_mode = BatchClipMode::kNone;
    RasterContentType raster_content = RasterContentType::kClassification;
    RasterResampling resampling = RasterResampling::kNearest;
    bool repair_geometry = true;
    SamplingMethod sampling_method = SamplingMethod::kUnknown;
    SamplingParameters sampling_parameters;
    // Per submission only. Never reuse an overwrite decision on retry.
    QStringList approved_outputs;
};

// Drop parameters that cannot apply to this operation before validation or execution.
BatchJobRequest EffectiveBatchRequest(BatchJobRequest request);

// Shared by queue preflight and the two CSV producers.
QString BatchCsvPath(BatchOperation operation, const QString& directory,
                     const QString& input, int task_id);

// Carries a lightweight progress snapshot suitable for queued Qt delivery.
struct BatchProgress {
    int job_id = 0;
    int percent = 0;
    QString stage;
};

// Captures the terminal or current outcome of one request, including partial
// work counts and non-fatal warnings that callers may present to the user.
struct BatchJobResult {
    int job_id = 0;
    BatchJobStatus status = BatchJobStatus::kQueued;
    QString input_path;
    QString output_path;
    qint64 processed_count = 0;
    qint64 skipped_count = 0;
    qint64 elapsed_milliseconds = 0;
    QString error_message;
    QStringList warnings;
};

// Cooperative cancellation handle whose copies share one atomic flag. The
// handle is safe to copy into a worker while cancellation is requested by a
// controller thread; cancellation is monotonic and cannot be reset.
class BatchCancellationToken {
public:
    // Creates an independent, initially non-cancelled shared state.
    /**
     * @brief Creates an instance with an empty, valid initial state.
     */
    BatchCancellationToken();

    // Requests cancellation for this token and every copy sharing its state.
    /**
     * @brief Requests cancellation of requested state at the next safe observation point.
     */
    void Cancel() const;

    // Returns true after any copy has requested cancellation.
    /**
     * @brief Reports whether is cancelled is currently true.
     */
    bool IsCancelled() const;

private:
    std::shared_ptr<std::atomic_bool> cancelled_;
};

// Validates the lifecycle edge without mutating a job. Queued jobs may start,
// fail, or cancel; running jobs may complete, fail, or cancel; all terminal
// states and self-transitions reject further movement.
/**
 * @brief Reports whether is valid transition is currently true.
 */
bool IsValidTransition(BatchJobStatus from, BatchJobStatus to);

}  // namespace sampling

Q_DECLARE_METATYPE(sampling::BatchProgress)
Q_DECLARE_METATYPE(sampling::BatchJobResult)

#endif  // SRC_CORE_BATCH_JOB_H_
