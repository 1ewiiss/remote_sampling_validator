#include "batch_report_generator.h"

#include <utility>

#include <QDir>
#include <QFileInfo>

#include "accuracy_calculator.h"
#include "report_exporter.h"
#include "sample_io.h"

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
        const QString base_name = QFileInfo(task.input_path).completeBaseName();
        task.output_path = QDir(absolute_output_directory).filePath(
            QString("%1_%2_accuracy_report.csv")
                .arg(task.task_id, 3, 10, QLatin1Char('0'))
                .arg(base_name.isEmpty() ? QString("samples") : base_name));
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
        task.status = BatchTaskStatus::kRunning;
        task.progress = 10;
        Notify(task, progress_callback);

        QVector<Sample> samples;
        OperationResult result = SampleIo::ImportCsv(task.input_path, &samples);
        if (!result.ok) {
            FailTask(result, &task, progress_callback);
            ++failed_count;
            continue;
        }
        task.total_samples = samples.size();
        task.progress = 40;
        Notify(task, progress_callback);

        AccuracyReport report;
        report.task_name = QFileInfo(task.input_path).completeBaseName();
        if (!samples.isEmpty()) {
            report.sampling_method = samples.front().sampling_method;
        }
        result = AccuracyCalculator::Calculate(samples, &report);
        if (!result.ok) {
            FailTask(result, &task, progress_callback);
            ++failed_count;
            continue;
        }
        task.confirmed_samples = report.confirmed_samples;
        task.progress = 75;
        Notify(task, progress_callback);

        result = ReportExporter::ExportCsv(report, task.output_path);
        if (!result.ok) {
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
