#include "result_package_exporter.h"

#include <QDir>
#include <QFileInfo>
#include <QUuid>

#include "project_file.h"
#include "report_exporter.h"
#include "sample_io.h"

namespace sampling {
namespace {

QString SafeDirectoryName(QString task_name) {
    task_name = task_name.trimmed();
    const QString invalid_characters = QStringLiteral("<>:\"/\\|?*");
    for (int index = 0; index < task_name.size(); ++index) {
        const QChar character = task_name[index];
        if (character.unicode() < 0x20 ||
            invalid_characters.contains(character)) {
            task_name[index] = QLatin1Char('_');
        }
    }
    while (task_name.endsWith(QLatin1Char(' ')) ||
           task_name.endsWith(QLatin1Char('.'))) {
        task_name.chop(1);
    }
    return task_name.isEmpty()
               ? QStringLiteral("validation_task")
               : task_name;
}

OperationResult CleanupAfterFailure(
    const QString& temporary_directory,
    const OperationResult& failure) {
    QDir(temporary_directory).removeRecursively();
    return failure;
}

}  // namespace

QVector<Sample> ResultPackageExporter::InterpretedSamples(
    const QVector<Sample>& samples) {
    QVector<Sample> interpreted;
    interpreted.reserve(samples.size());
    for (const Sample& sample : samples) {
        if (sample.review_status != ReviewStatus::kPending) {
            interpreted.push_back(sample);
        }
    }
    return interpreted;
}

ResultExportAvailability ResultPackageExporter::Availability(
    const QVector<Sample>& samples,
    bool has_valid_accuracy_report) {
    ResultExportAvailability availability;
    availability.can_export_samples = !samples.isEmpty();
    availability.can_export_interpretations =
        !InterpretedSamples(samples).isEmpty();
    availability.can_export_accuracy = has_valid_accuracy_report;
    availability.can_export_package =
        availability.can_export_samples &&
        availability.can_export_interpretations;
    return availability;
}

OperationResult ResultPackageExporter::ExportInterpretationCsv(
    const QVector<Sample>& samples,
    const QString& file_path,
    int* exported_count) {
    if (exported_count != nullptr) {
        *exported_count = 0;
    }
    const QVector<Sample> interpreted = InterpretedSamples(samples);
    if (interpreted.isEmpty()) {
        return OperationResult::Fail(
            "No interpreted samples are available for export");
    }
    const OperationResult result =
        SampleIo::ExportCsv(interpreted, file_path);
    if (result.ok && exported_count != nullptr) {
        *exported_count = interpreted.size();
    }
    return result;
}

OperationResult ResultPackageExporter::ExportPackage(
    const QString& task_name,
    const QVector<Sample>& samples,
    const AccuracyReport& report,
    const QJsonObject& project_json,
    const QString& parent_directory,
    const QDateTime& export_time,
    ResultPackageSummary* summary) {
    if (summary == nullptr) {
        return OperationResult::Fail("Result package summary output is null");
    }
    if (samples.isEmpty()) {
        return OperationResult::Fail("Result package has no samples");
    }
    const QVector<Sample> interpreted = InterpretedSamples(samples);
    if (interpreted.isEmpty()) {
        return OperationResult::Fail(
            "Result package has no interpreted samples");
    }
    if (!export_time.isValid()) {
        return OperationResult::Fail("Result package export time is invalid");
    }

    const QFileInfo parent_info(parent_directory.trimmed());
    if (!parent_info.exists() || !parent_info.isDir()) {
        return OperationResult::Fail(
            "Result package parent directory does not exist");
    }
    QDir parent(parent_info.absoluteFilePath());
    const QString base_name =
        SafeDirectoryName(task_name) + QLatin1Char('_') +
        export_time.toLocalTime().toString(QStringLiteral("yyyyMMdd_HHmmss"));

    QString final_name = base_name;
    int suffix = 2;
    while (parent.exists(final_name)) {
        final_name = base_name + QLatin1Char('_') + QString::number(suffix);
        ++suffix;
    }

    const QString temporary_name =
        QLatin1Char('.') + final_name + QStringLiteral(".tmp-") +
        QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!parent.mkpath(temporary_name)) {
        return OperationResult::Fail(
            "Cannot create result package temporary directory");
    }

    const QString temporary_path = parent.absoluteFilePath(temporary_name);
    const QDir temporary(temporary_path);
    const QString sampling_path =
        temporary.filePath(QStringLiteral("sampling_points.csv"));
    const QString interpretation_path =
        temporary.filePath(QStringLiteral("interpretation_results.csv"));
    const QString report_path =
        temporary.filePath(QStringLiteral("accuracy_report.csv"));
    const QString project_path =
        temporary.filePath(QStringLiteral("project.json"));

    OperationResult result = SampleIo::ExportCsv(samples, sampling_path);
    if (!result.ok) {
        return CleanupAfterFailure(temporary_path, result);
    }
    result = SampleIo::ExportCsv(interpreted, interpretation_path);
    if (!result.ok) {
        return CleanupAfterFailure(temporary_path, result);
    }
    result = ReportExporter::ExportCsv(report, report_path);
    if (!result.ok) {
        return CleanupAfterFailure(temporary_path, result);
    }
    result = ProjectFile::SaveJsonObject(project_json, project_path);
    if (!result.ok) {
        return CleanupAfterFailure(temporary_path, result);
    }

    if (!parent.rename(temporary_name, final_name)) {
        return CleanupAfterFailure(
            temporary_path,
            OperationResult::Fail(
                "Cannot commit result package directory"));
    }

    const QDir output(parent.absoluteFilePath(final_name));
    ResultPackageSummary next_summary;
    next_summary.output_directory = output.absolutePath();
    next_summary.sampling_points_path =
        output.filePath(QStringLiteral("sampling_points.csv"));
    next_summary.interpretation_results_path =
        output.filePath(QStringLiteral("interpretation_results.csv"));
    next_summary.accuracy_report_path =
        output.filePath(QStringLiteral("accuracy_report.csv"));
    next_summary.project_path =
        output.filePath(QStringLiteral("project.json"));
    next_summary.total_samples = samples.size();
    next_summary.interpreted_samples = interpreted.size();
    next_summary.pending_samples = samples.size() - interpreted.size();
    *summary = std::move(next_summary);
    return OperationResult::Ok("Result package exported successfully");
}

}  // namespace sampling
