#include "batch_report_generator.h"

#include <algorithm>
#include <utility>

#include <QDir>
#include <QFileInfo>

#include "accuracy_calculator.h"
#include "report_exporter.h"
#include "sample_csv_stream.h"

namespace sampling {
namespace {

void Notify(
    const BatchReportTask& task,
    const BatchReportProgressCallback& callback) {
    if (callback) {
        callback(task);
    }
}

void FailTask(
    const OperationResult& result,
    BatchReportTask* task,
    const BatchReportProgressCallback& callback) {
    task->status = BatchTaskStatus::kFailed;
    task->progress = 100;
    task->error_message = result.message;
    Notify(*task, callback);
}

}  // namespace

OperationResult BatchReportGenerator::Run(
    const QStringList& sample_csv_paths,
    const QString& output_directory,
    QVector<BatchReportTask>* tasks,
    const BatchReportProgressCallback& progress_callback) {
    return Run(
        sample_csv_paths,
        output_directory,
        tasks,
        BatchCancellationToken(),
        progress_callback);
}

OperationResult BatchReportGenerator::Run(
    const QStringList& sample_csv_paths,
    const QString& output_directory,
    QVector<BatchReportTask>* tasks,
    const BatchCancellationToken& cancellation,
    const BatchReportProgressCallback& progress_callback,
    const QStringList& approved_outputs) {
    if (tasks == nullptr) {
        return OperationResult::Fail("Batch report task output is null");
    }
    if (sample_csv_paths.isEmpty()) {
        return OperationResult::Fail("Batch sample list is empty");
    }
    if (output_directory.trimmed().isEmpty()) {
        return OperationResult::Fail("Batch report directory is empty");
    }

    QVector<BatchReportTask> next_tasks;
    next_tasks.reserve(sample_csv_paths.size());
    const QString absolute_output_directory =
        QDir(output_directory).absolutePath();
    for (int index = 0; index < sample_csv_paths.size(); ++index) {
        BatchReportTask task;
        task.task_id = index + 1;
        task.input_path =
            QFileInfo(sample_csv_paths[index]).absoluteFilePath();
        task.output_path = BatchCsvPath(
            BatchOperation::kAccuracyReport, absolute_output_directory, task.input_path, task.task_id);
        next_tasks.push_back(std::move(task));
        Notify(next_tasks.back(), progress_callback);
    }

    if (!QDir().mkpath(absolute_output_directory)) {
        const OperationResult error = OperationResult::Fail(
            "Cannot create batch report directory");
        for (BatchReportTask& task : next_tasks) {
            FailTask(error, &task, progress_callback);
        }
        *tasks = std::move(next_tasks);
        return error;
    }

    int completed_count = 0;
    int failed_count = 0;
    for (BatchReportTask& task : next_tasks) {
        if (cancellation.IsCancelled()) {
            task.status = BatchTaskStatus::kCancelled;
            task.progress = 100;
            task.error_message = "Batch report generation cancelled";
            Notify(task, progress_callback);
            *tasks = std::move(next_tasks);
            return OperationResult::Fail("Batch report generation cancelled");
        }
        task.status = BatchTaskStatus::kRunning;
        task.progress = 10;
        Notify(task, progress_callback);

        AccuracyAccumulator accumulator;
        AccuracyExclusions exclusions;
        SamplingMethod sampling_method = SamplingMethod::kUnknown;
        bool has_sampling_method = false;
        SampleCsvStreamReader reader;
        OperationResult result = reader.Open(task.input_path);
        while (result.ok) {
            if (cancellation.IsCancelled()) {
                task.status = BatchTaskStatus::kCancelled;
                task.progress = 100;
                task.error_message = "Batch report generation cancelled";
                Notify(task, progress_callback);
                *tasks = std::move(next_tasks);
                return OperationResult::Fail(
                    "Batch report generation cancelled");
            }
            Sample sample;
            bool has_value = false;
            result = reader.ReadNext(&sample, &has_value);
            if (!result.ok || !has_value) {
                break;
            }
            if (exclusions.Include(sample)) {
                if (!has_sampling_method) {
                    sampling_method = sample.sampling_method;
                    has_sampling_method = true;
                } else if (sampling_method != sample.sampling_method) {
                    sampling_method = SamplingMethod::kUnknown;
                }
                result = accumulator.Add(sample);
                if (!result.ok) break;
            }
            // Reading and aggregation stay on the worker thread; periodic
            // callbacks keep the UI responsive without retaining CSV rows.
            if (reader.rows_read() % 1000 == 0) {
                task.progress = std::min(39, 10 + static_cast<int>(reader.rows_read() / 1000));
                Notify(task, progress_callback);
            }
        }
        task.total_samples = static_cast<int>(reader.rows_read());
        reader.Close();
        if (!result.ok) {
            FailTask(result, &task, progress_callback);
            ++failed_count;
            continue;
        }
        task.progress = 40;
        Notify(task, progress_callback);

        AccuracyReport report;
        report.task_name = QFileInfo(task.input_path).completeBaseName();
        if (has_sampling_method) {
            report.sampling_method = sampling_method;
        }
        result = accumulator.Finalize(
            &report,
            [&cancellation]() { return cancellation.IsCancelled(); });
        if (!result.ok) {
            if (cancellation.IsCancelled()) {
                task.status = BatchTaskStatus::kCancelled;
                task.progress = 100;
                task.error_message = "Batch report generation cancelled";
                Notify(task, progress_callback);
                *tasks = std::move(next_tasks);
                return OperationResult::Fail(
                    "Batch report generation cancelled");
            }
            if (!has_sampling_method) {
                result.message += QStringLiteral(" — ") + exclusions.Summary();
            }
            FailTask(result, &task, progress_callback);
            ++failed_count;
            continue;
        }
        report.total_samples = task.total_samples;
        task.confirmed_samples = report.confirmed_samples;
        if (task.total_samples != task.confirmed_samples) {
            task.exclusion_summary = exclusions.Summary();
        }
        task.progress = 75;
        Notify(task, progress_callback);

        if (cancellation.IsCancelled()) {
            task.status = BatchTaskStatus::kCancelled;
            task.progress = 100;
            task.error_message = "Batch report generation cancelled";
            Notify(task, progress_callback);
            *tasks = std::move(next_tasks);
            return OperationResult::Fail("Batch report generation cancelled");
        }

        if (QFileInfo::exists(task.output_path) && !approved_outputs.contains(task.output_path)) {
            FailTask(OperationResult::Fail(QStringLiteral("未确认覆盖报告文件：") + task.output_path),
                     &task, progress_callback);
            ++failed_count;
            continue;
        }
        result = ReportExporter::ExportCsv(
            report,
            task.output_path,
            [&cancellation]() { return cancellation.IsCancelled(); });
        if (!result.ok) {
            if (cancellation.IsCancelled()) {
                task.status = BatchTaskStatus::kCancelled;
                task.progress = 100;
                task.error_message = "Batch report generation cancelled";
                Notify(task, progress_callback);
                *tasks = std::move(next_tasks);
                return OperationResult::Fail(
                    "Batch report generation cancelled");
            }
            FailTask(result, &task, progress_callback);
            ++failed_count;
            continue;
        }
        task.status = BatchTaskStatus::kCompleted;
        task.progress = 100;
        ++completed_count;
        Notify(task, progress_callback);
    }

    *tasks = std::move(next_tasks);
    if (failed_count > 0) {
        return OperationResult::Fail(
            QString("Report batch completed %1 task(s) and failed %2 task(s)")
                .arg(completed_count)
                .arg(failed_count));
    }
    return OperationResult::Ok(
        QString("Report batch completed %1 task(s)").arg(completed_count));
}

}  // namespace sampling
