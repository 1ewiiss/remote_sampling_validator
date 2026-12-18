#include "batch_job.h"

#include <QDir>
#include <QFileInfo>

namespace sampling {

QString BatchCsvPath(BatchOperation operation, const QString& directory,
                     const QString& input, int task_id) {
    const bool sample = operation == BatchOperation::kSample;
    QString base = QFileInfo(input).completeBaseName();
    if (base.isEmpty()) base = sample ? "roi" : "samples";
    const QString prefix = QString::number(task_id).rightJustified(3, '0');
    return QDir(directory).absoluteFilePath(
        prefix + "_" + base + (sample ? "_samples.csv" : "_accuracy_report.csv"));
}

BatchJobRequest EffectiveBatchRequest(BatchJobRequest request) {
    const auto operation = request.operation;
    if (request.dataset_type != BatchDatasetType::kCsv ||
        operation == BatchOperation::kAccuracyReport) {
        request.source_crs.clear();
    }
    if (operation != BatchOperation::kReproject && operation != BatchOperation::kProcess) {
        request.target_crs.clear();
    }
    if (request.dataset_type != BatchDatasetType::kRaster || request.target_crs.trimmed().isEmpty()) {
        request.resampling = RasterResampling::kNearest;
    }
    if (operation == BatchOperation::kClip || operation == BatchOperation::kSample) {
        if (request.clip_mode == BatchClipMode::kNone) {
            request.clip_mode = BatchClipMode::kSharedStudyArea;
        }
    } else if (operation != BatchOperation::kProcess) {
        request.clip_mode = BatchClipMode::kNone;
    }
    if (request.clip_mode == BatchClipMode::kNone) request.study_area_path.clear();
    return request;
}

BatchCancellationToken::BatchCancellationToken()
    : cancelled_(std::make_shared<std::atomic_bool>(false)) {}

void BatchCancellationToken::Cancel() const {
    cancelled_->store(true, std::memory_order_release);
}

bool BatchCancellationToken::IsCancelled() const {
    return cancelled_->load(std::memory_order_acquire);
}

bool IsValidTransition(BatchJobStatus from, BatchJobStatus to) {
    switch (from) {
        case BatchJobStatus::kQueued:
            return to == BatchJobStatus::kRunning
                   || to == BatchJobStatus::kFailed
                   || to == BatchJobStatus::kCancelled;
        case BatchJobStatus::kRunning:
            return to == BatchJobStatus::kCompleted
                   || to == BatchJobStatus::kFailed
                   || to == BatchJobStatus::kCancelled;
        case BatchJobStatus::kCompleted:
        case BatchJobStatus::kFailed:
        case BatchJobStatus::kCancelled:
            return false;
    }
    return false;
}

}  // namespace sampling
