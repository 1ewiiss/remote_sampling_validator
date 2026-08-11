#include "batch_summary_writer.h"

#include <QSaveFile>

namespace sampling {
namespace {

QByteArray QuoteField(const QString& value) {
    QString escaped = value;
    escaped.replace('"', "\"\"");
    return ('"' + escaped + '"').toUtf8();
}

QByteArray CsvRecord(const QStringList& fields) {
    QByteArray record;
    for (int index = 0; index < fields.size(); ++index) {
        if (index > 0) {
            record += ',';
        }
        record += QuoteField(fields[index]);
    }
    record += "\r\n";
    return record;
}

QString OperationName(BatchOperation operation) {
    switch (operation) {
        case BatchOperation::kImport:
            return "import";
        case BatchOperation::kClip:
            return "clip";
        case BatchOperation::kReproject:
            return "reproject";
        case BatchOperation::kProcess:
            return "process";
        case BatchOperation::kSample:
            return "sample";
        case BatchOperation::kAccuracyReport:
            return "accuracy_report";
    }
    return "unknown";
}

QString DatasetTypeName(BatchDatasetType type) {
    switch (type) {
        case BatchDatasetType::kRaster:
            return "raster";
        case BatchDatasetType::kVector:
            return "vector";
        case BatchDatasetType::kCsv:
            return "csv";
    }
    return "unknown";
}

QString StatusName(BatchJobStatus status) {
    switch (status) {
        case BatchJobStatus::kQueued:
            return "queued";
        case BatchJobStatus::kRunning:
            return "running";
        case BatchJobStatus::kCompleted:
            return "completed";
        case BatchJobStatus::kFailed:
            return "failed";
        case BatchJobStatus::kCancelled:
            return "cancelled";
    }
    return "unknown";
}

OperationResult WriteRecord(
    QSaveFile* file,
    const QStringList& fields) {
    const QByteArray record = CsvRecord(fields);
    if (file->write(record) != record.size()) {
        file->cancelWriting();
        return OperationResult::Fail(
            "Cannot write batch summary: " + file->errorString());
    }
    return OperationResult::Ok();
}

}  // namespace

OperationResult BatchSummaryWriter::WriteCsv(
    const QVector<BatchSummaryEntry>& entries,
    const QString& output_path) {
    if (output_path.trimmed().isEmpty()) {
        return OperationResult::Fail("Batch summary output path is empty");
    }

    QSaveFile file(output_path);
    if (!file.open(QIODevice::WriteOnly)) {
        return OperationResult::Fail(
            "Cannot open batch summary output: " + file.errorString());
    }
    const QByteArray bom = QByteArray::fromHex("efbbbf");
    if (file.write(bom) != bom.size()) {
        file.cancelWriting();
        return OperationResult::Fail(
            "Cannot write batch summary BOM: " + file.errorString());
    }

    OperationResult result = WriteRecord(
        &file,
        {"job_id", "input_path", "output_path", "operation",
         "dataset_type", "source_crs", "target_crs", "processed_count",
         "skipped_count", "elapsed_milliseconds", "status", "error_message",
         "warnings"});
    for (const BatchSummaryEntry& entry : entries) {
        if (!result.ok) {
            return result;
        }
        const BatchJobResult& job = entry.result;
        result = WriteRecord(
            &file,
            {QString::number(entry.request.id),
             job.input_path.isEmpty()
                 ? entry.request.input_path : job.input_path,
             job.output_path.isEmpty()
                 ? entry.request.output_path : job.output_path,
             OperationName(entry.request.operation),
             DatasetTypeName(entry.request.dataset_type),
             entry.request.source_crs,
             entry.request.target_crs,
             QString::number(job.processed_count),
             QString::number(job.skipped_count),
             QString::number(job.elapsed_milliseconds),
             StatusName(job.status),
             job.error_message,
             job.warnings.join('\n')});
    }
    if (!result.ok) {
        return result;
    }
    if (!file.commit()) {
        return OperationResult::Fail(
            "Cannot commit batch summary output: " + file.errorString());
    }
    return OperationResult::Ok("Batch summary exported successfully");
}

}  // namespace sampling
