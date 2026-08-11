#include "batch_metadata_reader.h"

#include <utility>

#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QStringList>

namespace sampling {
namespace {

void Notify(
    const BatchMetadataTask& task,
    const BatchMetadataProgressCallback& callback) {
    if (callback) {
        callback(task);
    }
}

QString StatusToString(BatchTaskStatus status) {
    switch (status) {
        case BatchTaskStatus::kRunning:
            return "Running";
        case BatchTaskStatus::kCompleted:
            return "Completed";
        case BatchTaskStatus::kFailed:
            return "Failed";
        case BatchTaskStatus::kQueued:
        default:
            return "Queued";
    }
}

QString EscapeCsvField(QString value) {
    if (!value.contains(',') && !value.contains('"')
        && !value.contains('\r') && !value.contains('\n')) {
        return value;
    }
    value.replace("\"", "\"\"");
    return '"' + value + '"';
}

QString CsvLine(const QStringList& fields) {
    QStringList escaped;
    escaped.reserve(fields.size());
    for (const QString& field : fields) {
        escaped.push_back(EscapeCsvField(field));
    }
    return escaped.join(',');
}

}  // namespace

OperationResult BatchMetadataReader::Run(
    const QStringList& raster_paths,
    const QString& output_csv_path,
    QVector<BatchMetadataTask>* tasks,
    const BatchMetadataProgressCallback& progress_callback) {
    if (tasks == nullptr) {
        return OperationResult::Fail("Batch metadata task output is null");
    }
    if (raster_paths.isEmpty()) {
        return OperationResult::Fail("Batch raster list is empty");
    }
    if (output_csv_path.trimmed().isEmpty()) {
        return OperationResult::Fail("Metadata report path is empty");
    }

    QVector<BatchMetadataTask> next_tasks;
    next_tasks.reserve(raster_paths.size());
    const QString absolute_output_path =
        QFileInfo(output_csv_path).absoluteFilePath();
    const QString output_directory =
        QFileInfo(absolute_output_path).absolutePath();
    if (!QDir().mkpath(output_directory)) {
        return OperationResult::Fail(
            "Cannot create metadata report directory: " + output_directory);
    }
    for (int index = 0; index < raster_paths.size(); ++index) {
        BatchMetadataTask task;
        task.task_id = index + 1;
        task.input_path = QFileInfo(raster_paths[index]).absoluteFilePath();
        task.output_path = absolute_output_path;
        next_tasks.push_back(std::move(task));
        Notify(next_tasks.back(), progress_callback);
    }

    int failed_count = 0;
    for (BatchMetadataTask& task : next_tasks) {
        task.status = BatchTaskStatus::kRunning;
        task.progress = 10;
        Notify(task, progress_callback);

        RasterReader reader;
        RasterOpenOptions open_options;
        open_options.build_preview = false;
        const OperationResult result =
            reader.Open(task.input_path, open_options);
        if (!result.ok) {
            task.status = BatchTaskStatus::kFailed;
            task.progress = 100;
            task.error_message = result.message;
            ++failed_count;
            Notify(task, progress_callback);
            continue;
        }
        task.raster_info = reader.info();
        task.progress = 80;
        Notify(task, progress_callback);
        task.status = BatchTaskStatus::kCompleted;
        task.progress = 100;
    }

    QStringList lines;
    lines.push_back(CsvLine(
        {"task_id", "input_path", "output_path", "status", "width",
         "height", "band_count", "data_type", "projection_wkt",
         "min_x", "min_y", "max_x", "max_y", "error_message"}));
    for (const BatchMetadataTask& task : next_tasks) {
        lines.push_back(CsvLine(
            {QString::number(task.task_id), task.input_path, task.output_path,
             StatusToString(task.status),
             task.status == BatchTaskStatus::kCompleted
                 ? QString::number(task.raster_info.width) : QString(),
             task.status == BatchTaskStatus::kCompleted
                 ? QString::number(task.raster_info.height) : QString(),
             task.status == BatchTaskStatus::kCompleted
                 ? QString::number(task.raster_info.band_count) : QString(),
             task.status == BatchTaskStatus::kCompleted
                 ? task.raster_info.data_type_name : QString(),
             task.status == BatchTaskStatus::kCompleted
                 ? task.raster_info.projection_wkt : QString(),
             task.status == BatchTaskStatus::kCompleted
                 ? QString::number(task.raster_info.extent.min_x, 'g', 17)
                 : QString(),
             task.status == BatchTaskStatus::kCompleted
                 ? QString::number(task.raster_info.extent.min_y, 'g', 17)
                 : QString(),
             task.status == BatchTaskStatus::kCompleted
                 ? QString::number(task.raster_info.extent.max_x, 'g', 17)
                 : QString(),
             task.status == BatchTaskStatus::kCompleted
                 ? QString::number(task.raster_info.extent.max_y, 'g', 17)
                 : QString(),
             task.error_message}));
    }

    QSaveFile file(absolute_output_path);
    if (!file.open(QIODevice::WriteOnly)) {
        const QString error = "Cannot open metadata report: " + file.errorString();
        for (BatchMetadataTask& task : next_tasks) {
            if (task.status == BatchTaskStatus::kCompleted) {
                task.status = BatchTaskStatus::kFailed;
                task.error_message = error;
                ++failed_count;
            }
            Notify(task, progress_callback);
        }
        *tasks = std::move(next_tasks);
        return OperationResult::Fail(error);
    }
    QByteArray output = QByteArray::fromHex("efbbbf");
    output += lines.join("\r\n").toUtf8();
    output += "\r\n";
    if (file.write(output) != output.size() || !file.commit()) {
        const QString error = "Cannot write metadata report: " + file.errorString();
        for (BatchMetadataTask& task : next_tasks) {
            if (task.status == BatchTaskStatus::kCompleted) {
                task.status = BatchTaskStatus::kFailed;
                task.error_message = error;
                ++failed_count;
            }
            Notify(task, progress_callback);
        }
        *tasks = std::move(next_tasks);
        return OperationResult::Fail(error);
    }

    // Completed is observable only after the shared metadata CSV is durable.
    for (const BatchMetadataTask& task : next_tasks) {
        if (task.status == BatchTaskStatus::kCompleted) {
            Notify(task, progress_callback);
        }
    }
    *tasks = std::move(next_tasks);
    if (failed_count > 0) {
        return OperationResult::Fail(
            QString("Metadata batch failed %1 task(s)").arg(failed_count));
    }
    return OperationResult::Ok("Metadata batch completed successfully");
}

}  // namespace sampling
