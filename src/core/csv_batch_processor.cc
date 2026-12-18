#include "csv_batch_processor.h"

#include <algorithm>
#include <cmath>

#include <QElapsedTimer>
#include <QPointF>
#include <QVector>

#include "crs_service.h"
#include "dataset_inspector.h"
#include "sample_csv_stream.h"
#include "spatial_filter.h"

namespace sampling {
namespace {

constexpr int kChunkSize = 4096;

BatchJobResult Finish(BatchJobResult result, BatchJobStatus status,
                      const QString& error, const QElapsedTimer& timer) {
    result.status = status;
    result.error_message = error;
    result.elapsed_milliseconds = timer.elapsed();
    return result;
}

void Report(const BatchJobRequest& request, int percent, const QString& stage,
            const std::function<void(const BatchProgress&)>& progress) {
    if (!progress) {
        return;
    }
    BatchProgress update;
    update.job_id = request.id;
    update.percent = std::clamp(percent, 0, 100);
    update.stage = stage;
    progress(update);
}

}  // namespace

BatchJobResult CsvBatchProcessor::Run(
    const BatchJobRequest& raw_request,
    const BatchCancellationToken& cancellation,
    const std::function<void(const BatchProgress&)>& progress) {
    const auto request = EffectiveBatchRequest(raw_request);
    QElapsedTimer timer;
    timer.start();
    BatchJobResult result;
    result.job_id = request.id;
    result.status = BatchJobStatus::kRunning;
    result.input_path = request.input_path;
    result.output_path = request.output_path;

    if (cancellation.IsCancelled()) {
        return Finish(result, BatchJobStatus::kCancelled, QString(), timer);
    }
    if (request.dataset_type != BatchDatasetType::kCsv) {
        return Finish(result, BatchJobStatus::kFailed,
                      "CSV processor requires a CSV request", timer);
    }
    if (request.operation != BatchOperation::kImport
        && request.operation != BatchOperation::kClip
        && request.operation != BatchOperation::kReproject
        && request.operation != BatchOperation::kProcess) {
        return Finish(result, BatchJobStatus::kFailed,
                      "CSV processor does not support this operation", timer);
    }
    if (request.output_path.trimmed().isEmpty()) {
        return Finish(result, BatchJobStatus::kFailed,
                      "CSV batch output path is empty", timer);
    }

    try {
        Report(request, 0, "Inspecting CSV input", progress);
    } catch (...) {
        return Finish(result, BatchJobStatus::kFailed,
                      "CSV progress callback failed", timer);
    }
    const OperationResult preflight =
        DatasetInspector::ValidateRequest(request, &result.warnings);
    if (!preflight.ok) {
        return Finish(result, BatchJobStatus::kFailed,
                      preflight.message, timer);
    }

    const QString target_crs = request.target_crs.trimmed().isEmpty()
                                   ? request.source_crs
                                   : request.target_crs;
    const bool filter_rows = request.operation == BatchOperation::kClip
                             || request.clip_mode != BatchClipMode::kNone;
    SpatialFilter spatial_filter;
    if (filter_rows) {
        const OperationResult filter_result = SpatialFilter::Open(
            request.study_area_path, target_crs, &spatial_filter);
        if (!filter_result.ok) {
            return Finish(result, BatchJobStatus::kFailed,
                          filter_result.message, timer);
        }
    }

    SampleCsvStreamReader reader;
    OperationResult io_result = reader.Open(request.input_path);
    if (!io_result.ok) {
        return Finish(result, BatchJobStatus::kFailed,
                      io_result.message, timer);
    }
    // Stream directly into QSaveFile-backed output so memory stays bounded and
    // cancellation never publishes a partial converted CSV.
    SampleCsvStreamWriter writer;
    io_result = writer.Open(request.output_path);
    if (!io_result.ok) {
        return Finish(result, BatchJobStatus::kFailed,
                      io_result.message, timer);
    }

    int chunk_number = 0;
    bool at_end = false;
    while (!at_end) {
        if (cancellation.IsCancelled()) {
            return Finish(result, BatchJobStatus::kCancelled, QString(), timer);
        }
        QVector<Sample> samples;
        samples.reserve(kChunkSize);
        for (int index = 0; index < kChunkSize; ++index) {
            Sample sample;
            bool has_value = false;
            const OperationResult read_result =
                reader.ReadNext(&sample, &has_value);
            if (!read_result.ok) {
                return Finish(result, BatchJobStatus::kFailed,
                              read_result.message, timer);
            }
            if (!has_value) {
                at_end = true;
                break;
            }
            if (sample.sample_id <= 0) {
                return Finish(
                    result, BatchJobStatus::kFailed,
                    QString("CSV record %1 has a non-positive sample_id")
                        .arg(reader.rows_read() + 1), timer);
            }
            samples.push_back(sample);
        }
        if (samples.isEmpty()) {
            continue;
        }
        if (cancellation.IsCancelled()) {
            return Finish(result, BatchJobStatus::kCancelled, QString(), timer);
        }

        if (request.source_crs.trimmed() != target_crs.trimmed()) {
            QVector<QPointF> points;
            points.reserve(samples.size());
            for (const Sample& sample : samples) {
                points.push_back(QPointF(sample.x, sample.y));
            }
            const OperationResult transform_result = CrsService::TransformPoints(
                request.source_crs, target_crs, &points);
            if (!transform_result.ok) {
                return Finish(result, BatchJobStatus::kFailed,
                              transform_result.message, timer);
            }
            for (int index = 0; index < samples.size(); ++index) {
                if (!std::isfinite(points[index].x())
                    || !std::isfinite(points[index].y())) {
                    return Finish(
                        result, BatchJobStatus::kFailed,
                        "CSV coordinate transformation produced a non-finite value",
                        timer);
                }
                samples[index].x = points[index].x();
                samples[index].y = points[index].y();
            }
        }

        for (const Sample& sample : samples) {
            if (filter_rows && !spatial_filter.Contains(sample.x, sample.y)) {
                ++result.skipped_count;
                continue;
            }
            const OperationResult write_result = writer.Write(sample);
            if (!write_result.ok) {
                return Finish(result, BatchJobStatus::kFailed,
                              write_result.message, timer);
            }
            ++result.processed_count;
        }
        ++chunk_number;
        try {
            Report(request, std::min(95, chunk_number),
                   "Processing CSV rows", progress);
        } catch (...) {
            return Finish(result, BatchJobStatus::kFailed,
                          "CSV progress callback failed", timer);
        }
    }

    if (cancellation.IsCancelled()) {
        return Finish(result, BatchJobStatus::kCancelled, QString(), timer);
    }
    const auto paths = DatasetInspector::ValidateBatchPaths({request});
    if (!paths.ok) return Finish(result, BatchJobStatus::kFailed, paths.message, timer);
    io_result = writer.Commit();
    if (!io_result.ok) {
        return Finish(result, BatchJobStatus::kFailed,
                      io_result.message, timer);
    }
    try {
        Report(request, 100, "CSV output committed", progress);
    } catch (...) {
        // The transactional destination is already durable.
    }
    return Finish(result, BatchJobStatus::kCompleted, QString(), timer);
}

}  // namespace sampling
