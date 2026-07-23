#include "batch_sampler.h"

#include <utility>

#include <QDir>
#include <QFileInfo>

#include "raster_reader.h"
#include "sample_io.h"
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
        task.status = BatchTaskStatus::kRunning;
        task.progress = 10;
        Notify(task, progress_callback);
        const QString base_name = QFileInfo(task.input_path).completeBaseName();
        task.output_path = QDir(absolute_output_directory).filePath(
            QString("%1_%2_samples.csv")
                .arg(task.task_id, 3, 10, QLatin1Char('0'))
                .arg(base_name.isEmpty() ? QString("roi") : base_name));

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

        QVector<Sample> samples;
        result = SamplingFactory::Generate(
            method, raster_reader, &roi_reader, parameters, &samples);
        if (!result.ok) {
            task.status = BatchTaskStatus::kFailed;
            task.progress = 100;
            task.error_message = result.message;
            ++failed_count;
            Notify(task, progress_callback);
            continue;
        }
        task.progress = 80;
        Notify(task, progress_callback);

        result = SampleIo::ExportCsv(samples, task.output_path);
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
