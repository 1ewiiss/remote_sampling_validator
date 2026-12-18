#include "batch_sampler.h"

#include <utility>

#include <QDir>
#include <QFileInfo>

#include "raster_reader.h"
#include "sample_csv_stream.h"
#include "sampling_factory.h"
#include "vector_reader.h"

namespace sampling {
namespace {

void Notify(
    const BatchSamplingTask& task,
    const BatchSamplingProgressCallback& callback) {
    if (callback) {
        callback(task);
    }
}

}  // namespace

OperationResult BatchSampler::Run(
    const RasterReader* raster_reader,
    const QStringList& roi_paths,
    const QString& output_directory,
    SamplingMethod method,
    const SamplingParameters& parameters,
    QVector<BatchSamplingTask>* tasks,
    const BatchSamplingProgressCallback& progress_callback) {
    return Run(
        raster_reader,
        roi_paths,
        output_directory,
        method,
        parameters,
        tasks,
        BatchCancellationToken(),
        progress_callback);
}

OperationResult BatchSampler::Run(
    const RasterReader* raster_reader,
    const QStringList& roi_paths,
    const QString& output_directory,
    SamplingMethod method,
    const SamplingParameters& parameters,
    QVector<BatchSamplingTask>* tasks,
    const BatchCancellationToken& cancellation,
    const BatchSamplingProgressCallback& progress_callback,
    const QStringList& approved_outputs) {
    if (tasks == nullptr) {
        return OperationResult::Fail("Batch task output is null");
    }
    if (raster_reader == nullptr || !raster_reader->IsOpen()) {
        return OperationResult::Fail("Classification raster is not open");
    }
    if (roi_paths.isEmpty()) {
        return OperationResult::Fail("Batch ROI list is empty");
    }
    if (output_directory.trimmed().isEmpty()) {
        return OperationResult::Fail("Batch output directory is empty");
    }

    QVector<BatchSamplingTask> next_tasks;
    next_tasks.reserve(roi_paths.size());
    for (int index = 0; index < roi_paths.size(); ++index) {
        BatchSamplingTask task;
        task.task_id = index + 1;
        task.input_path = QFileInfo(roi_paths[index]).absoluteFilePath();
        next_tasks.push_back(std::move(task));
        Notify(next_tasks.back(), progress_callback);
    }
    const QString absolute_output_directory =
        QDir(output_directory).absolutePath();
    if (!QDir().mkpath(absolute_output_directory)) {
        for (BatchSamplingTask& task : next_tasks) {
            task.status = BatchTaskStatus::kFailed;
            task.progress = 100;
            task.error_message = "Cannot create batch output directory";
            Notify(task, progress_callback);
        }
        *tasks = std::move(next_tasks);
        return OperationResult::Fail("Cannot create batch output directory");
    }

    int completed_count = 0;
    int failed_count = 0;
    for (BatchSamplingTask& task : next_tasks) {
        if (cancellation.IsCancelled()) {
            task.status = BatchTaskStatus::kCancelled;
            task.progress = 100;
            task.error_message = "Batch sampling cancelled";
            Notify(task, progress_callback);
            *tasks = std::move(next_tasks);
            return OperationResult::Fail("Batch sampling cancelled");
        }
        task.status = BatchTaskStatus::kRunning;
        task.progress = 10;
        Notify(task, progress_callback);
        task.output_path = BatchCsvPath(
            BatchOperation::kSample, absolute_output_directory, task.input_path, task.task_id);

        VectorReader roi_reader;
        OperationResult result = roi_reader.OpenRoi(
            task.input_path, raster_reader->info().projection_wkt);
        if (!result.ok) {
            task.status = BatchTaskStatus::kFailed;
            task.progress = 100;
            task.error_message = result.message;
            ++failed_count;
            Notify(task, progress_callback);
            continue;
        }
        task.progress = 35;
        Notify(task, progress_callback);

        if (cancellation.IsCancelled()) {
            task.status = BatchTaskStatus::kCancelled;
            task.progress = 100;
            task.error_message = "Batch sampling cancelled";
            Notify(task, progress_callback);
            *tasks = std::move(next_tasks);
            return OperationResult::Fail("Batch sampling cancelled");
        }

        QVector<Sample> samples;
        result = SamplingFactory::Generate(
            method,
            raster_reader,
            &roi_reader,
            parameters,
            &samples,
            nullptr,
            [&cancellation]() { return cancellation.IsCancelled(); });
        if (!result.ok) {
            if (cancellation.IsCancelled()) {
                task.status = BatchTaskStatus::kCancelled;
                task.progress = 100;
                task.error_message = "Batch sampling cancelled";
                Notify(task, progress_callback);
                *tasks = std::move(next_tasks);
                return OperationResult::Fail("Batch sampling cancelled");
            }
            task.status = BatchTaskStatus::kFailed;
            task.progress = 100;
            task.error_message = result.message;
            ++failed_count;
            Notify(task, progress_callback);
            continue;
        }
        task.progress = 80;
        Notify(task, progress_callback);

        SampleCsvStreamWriter writer;
        result = writer.Open(task.output_path);
        for (const Sample& sample : samples) {
            if (!result.ok) {
                break;
            }
            if (cancellation.IsCancelled()) {
                writer.Cancel();
                task.status = BatchTaskStatus::kCancelled;
                task.progress = 100;
                task.error_message = "Batch sampling cancelled";
                Notify(task, progress_callback);
                *tasks = std::move(next_tasks);
                return OperationResult::Fail("Batch sampling cancelled");
            }
            result = writer.Write(sample);
        }
        if (result.ok && cancellation.IsCancelled()) {
            writer.Cancel();
            task.status = BatchTaskStatus::kCancelled;
            task.progress = 100;
            task.error_message = "Batch sampling cancelled";
            Notify(task, progress_callback);
            *tasks = std::move(next_tasks);
            return OperationResult::Fail("Batch sampling cancelled");
        }
        if (result.ok && QFileInfo::exists(task.output_path)
            && !approved_outputs.contains(task.output_path)) {
            result = OperationResult::Fail(QStringLiteral("未确认覆盖样本文件：") + task.output_path);
        }
        if (result.ok) {
            result = writer.Commit();
        } else {
            writer.Cancel();
        }
        if (!result.ok) {
            task.status = BatchTaskStatus::kFailed;
            task.progress = 100;
            task.error_message = result.message;
            ++failed_count;
            Notify(task, progress_callback);
            continue;
        }
        task.status = BatchTaskStatus::kCompleted;
        task.progress = 100;
        task.sample_count = samples.size();
        ++completed_count;
        Notify(task, progress_callback);
    }

    *tasks = std::move(next_tasks);
    if (failed_count > 0) {
        return OperationResult::Fail(
            QString("Batch completed %1 task(s) and failed %2 task(s)")
                .arg(completed_count)
                .arg(failed_count));
    }
    return OperationResult::Ok(
        QString("Batch completed %1 task(s)").arg(completed_count));
}

}  // namespace sampling
