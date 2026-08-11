#include "report_exporter.h"

#include <cmath>

#include <QByteArray>
#include <QSaveFile>
#include <QStringList>

#include "sample_io.h"

namespace sampling {
namespace {

QString EscapeCsvField(QString value) {
    if (!value.contains(',') && !value.contains('"')
        && !value.contains('\r') && !value.contains('\n')) {
        return value;
    }
    value.replace("\"", "\"\"");
    return '"' + value + '"';
}

QString CsvLine(const QStringList& fields) {
    QStringList escaped_fields;
    escaped_fields.reserve(fields.size());
    for (const QString& field : fields) {
        escaped_fields.push_back(EscapeCsvField(field));
    }
    return escaped_fields.join(',');
}

QString FormatMetric(double value) {
    return QString::number(value, 'g', 16);
}

OperationResult CancelledExport() {
    return OperationResult::Fail("Accuracy report export cancelled");
}

OperationResult ValidateReport(
    const AccuracyReport& report,
    const std::function<bool()>& cancellation) {
    const int class_count = report.class_list.size();
    if (class_count == 0) {
        return OperationResult::Fail("Accuracy report has no classes");
    }
    if (report.confusion_matrix.size() != class_count) {
        return OperationResult::Fail(
            "Accuracy report confusion-matrix row count is invalid");
    }
    for (int row = 0; row < class_count; ++row) {
        if (cancellation && cancellation()) {
            return CancelledExport();
        }
        if (report.confusion_matrix[row].size() != class_count) {
            return OperationResult::Fail(
                "Accuracy report confusion-matrix column count is invalid");
        }
        for (int count : report.confusion_matrix[row]) {
            if (count < 0) {
                return OperationResult::Fail(
                    "Accuracy report contains a negative sample count");
            }
        }
    }
    for (int class_label : report.class_list) {
        if (cancellation && cancellation()) {
            return CancelledExport();
        }
        if (!report.user_accuracy.contains(class_label)
            || !report.producer_accuracy.contains(class_label)
            || !std::isfinite(report.user_accuracy.value(class_label))
            || !std::isfinite(report.producer_accuracy.value(class_label))) {
            return OperationResult::Fail(
                "Accuracy report has incomplete class metrics");
        }
    }
    if (report.total_samples < 0 || report.confirmed_samples < 0
        || report.confirmed_samples > report.total_samples
        || !std::isfinite(report.overall_accuracy)
        || !std::isfinite(report.kappa)
        || !report.generate_time.isValid()) {
        return OperationResult::Fail("Accuracy report summary is invalid");
    }
    return OperationResult::Ok();
}

}  // namespace

OperationResult ReportExporter::ExportCsv(
    const AccuracyReport& report,
    const QString& file_path) {
    return ExportCsv(report, file_path, {});
}

OperationResult ReportExporter::ExportCsv(
    const AccuracyReport& report,
    const QString& file_path,
    const std::function<bool()>& cancellation) {
    if (file_path.trimmed().isEmpty()) {
        return OperationResult::Fail("Report output path is empty");
    }
    if (cancellation && cancellation()) {
        return CancelledExport();
    }
    const OperationResult validation_result = ValidateReport(report, cancellation);
    if (!validation_result.ok) {
        return validation_result;
    }

    QStringList lines;
    lines.push_back(CsvLine({"section", "task_information"}));
    lines.push_back(CsvLine({"task_name", report.task_name}));
    lines.push_back(CsvLine({"raster_path", report.raster_path}));
    lines.push_back(CsvLine({"roi_path", report.roi_path}));
    lines.push_back(CsvLine(
        {"sampling_method", SamplingMethodToString(report.sampling_method)}));
    lines.push_back(CsvLine({"total_samples", QString::number(report.total_samples)}));
    lines.push_back(CsvLine(
        {"confirmed_samples", QString::number(report.confirmed_samples)}));
    lines.push_back(QString());

    lines.push_back(CsvLine({"section", "confusion_matrix"}));
    QStringList matrix_header = {"ground_truth\\classified"};
    for (int class_label : report.class_list) {
        if (cancellation && cancellation()) {
            return CancelledExport();
        }
        matrix_header.push_back(QString::number(class_label));
    }
    matrix_header.append(
        {"sample_count", "error_count", "producer_accuracy"});
    lines.push_back(CsvLine(matrix_header));

    const int class_count = report.class_list.size();
    QVector<int> row_totals(class_count, 0);
    for (int row = 0; row < class_count; ++row) {
        if (cancellation && cancellation()) {
            return CancelledExport();
        }
        QStringList fields = {QString::number(report.class_list[row])};
        for (int column = 0; column < class_count; ++column) {
            const int count = report.confusion_matrix[row][column];
            row_totals[row] += count;
            fields.push_back(QString::number(count));
        }
        fields.push_back(QString::number(row_totals[row]));
        fields.push_back(QString::number(
            row_totals[row] - report.confusion_matrix[row][row]));
        fields.push_back(FormatMetric(
            report.producer_accuracy.value(report.class_list[row])));
        lines.push_back(CsvLine(fields));
    }
    lines.push_back(QString());

    lines.push_back(CsvLine({"section", "summary"}));
    lines.push_back(CsvLine(
        {"overall_accuracy", FormatMetric(report.overall_accuracy)}));
    lines.push_back(CsvLine({"kappa", FormatMetric(report.kappa)}));
    lines.push_back(CsvLine(
        {"generate_time",
         report.generate_time.toUTC().toString(Qt::ISODateWithMs)}));
    lines.push_back(QString());

    lines.push_back(CsvLine({"section", "class_metrics"}));
    lines.push_back(CsvLine(
        {"class_label", "sample_count", "error_count",
         "user_accuracy", "producer_accuracy"}));
    for (int index = 0; index < class_count; ++index) {
        if (cancellation && cancellation()) {
            return CancelledExport();
        }
        const int class_label = report.class_list[index];
        lines.push_back(CsvLine(
            {QString::number(class_label),
             QString::number(row_totals[index]),
             QString::number(
                 row_totals[index] - report.confusion_matrix[index][index]),
             FormatMetric(report.user_accuracy.value(class_label)),
             FormatMetric(report.producer_accuracy.value(class_label))}));
    }

    QSaveFile file(file_path);
    if (!file.open(QIODevice::WriteOnly)) {
        return OperationResult::Fail(
            "Cannot open report output file: " + file.errorString());
    }
    if (cancellation && cancellation()) {
        file.cancelWriting();
        return CancelledExport();
    }
    QByteArray output = QByteArray::fromHex("efbbbf");
    output += lines.join("\r\n").toUtf8();
    output += "\r\n";
    if (file.write(output) != output.size()) {
        file.cancelWriting();
        return OperationResult::Fail(
            "Cannot write report output file: " + file.errorString());
    }
    if (cancellation && cancellation()) {
        file.cancelWriting();
        return CancelledExport();
    }
    if (!file.commit()) {
        return OperationResult::Fail(
            "Cannot commit report output file: " + file.errorString());
    }
    return OperationResult::Ok("Accuracy report exported successfully");
}

OperationResult ReportExporter::ExportSampleDetailsCsv(
    const QVector<Sample>& samples,
    const QString& file_path) {
    return SampleIo::ExportCsv(samples, file_path);
}

}  // namespace sampling
