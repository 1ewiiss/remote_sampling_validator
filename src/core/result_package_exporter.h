#ifndef SRC_CORE_RESULT_PACKAGE_EXPORTER_H_
#define SRC_CORE_RESULT_PACKAGE_EXPORTER_H_

#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include "core_types.h"

namespace sampling {

struct ResultPackageSummary {
    QString output_directory;
    QString sampling_points_path;
    QString interpretation_results_path;
    QString accuracy_report_path;
    QString project_path;
    int total_samples = 0;
    int interpreted_samples = 0;
    int pending_samples = 0;
};

struct ResultExportAvailability {
    bool can_export_samples = false;
    bool can_export_interpretations = false;
    bool can_export_accuracy = false;
    bool can_export_package = false;
};

class ResultPackageExporter {
public:
    /**
     * @brief Provides the interpreted samples interface contract.
     */
    static QVector<Sample> InterpretedSamples(
        const QVector<Sample>& samples);

    /**
     * @brief Provides the availability interface contract.
     */
    static ResultExportAvailability Availability(
        const QVector<Sample>& samples,
        bool has_valid_accuracy_report);

    /**
     * @brief Exports interpretation csv to the requested destination.
     */
    static OperationResult ExportInterpretationCsv(
        const QVector<Sample>& samples,
        const QString& file_path,
        int* exported_count = nullptr);

    /**
     * @brief Exports package to the requested destination.
     */
    static OperationResult ExportPackage(
        const QString& task_name,
        const QVector<Sample>& samples,
        const AccuracyReport& report,
        const QJsonObject& project_json,
        const QString& parent_directory,
        const QDateTime& export_time,
        ResultPackageSummary* summary);
};

}  // namespace sampling

#endif  // SRC_CORE_RESULT_PACKAGE_EXPORTER_H_
