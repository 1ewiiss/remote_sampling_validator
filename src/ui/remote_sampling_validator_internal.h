#pragma once

#include "src/ui/remote_sampling_validator.h"

#include <QtCore/QDateTime>
#include <QtCore/QJsonObject>
#include <QtCore/QString>
#include <QtCore/QVector>
#include <QtWidgets/QTableWidgetItem>

namespace remote_sampling_validator_internal {

    enum BatchTaskColumn {
        kBatchTaskIdColumn = 0,
        kBatchTaskTypeColumn,
        kBatchTaskInputColumn,
        kBatchTaskOutputColumn,
        kBatchTaskStatusColumn,
        kBatchTaskProgressColumn,
        kBatchTaskSampleCountColumn,
        kBatchTaskCompletionTimeColumn,
        kBatchTaskErrorColumn,
        kBatchTaskColumnCount,
    };

    inline constexpr int kBatchTaskStatusRole = Qt::UserRole;
    inline constexpr int kBatchTaskProgressRole = Qt::UserRole + 1;

    struct BatchWorkerTask {
        int task_id = 0;
        QString input_path;
        QString planned_output_path;
        QString output_directory;
    };

    inline constexpr int kQualityLocationOrdinary = 0;
    inline constexpr int kQualityLocationPure = 1;
    inline constexpr int kQualityLocationBoundaryOrMixed = 2;

    class SortableNumericTableWidgetItem :
        public QTableWidgetItem {
    public:
        SortableNumericTableWidgetItem(
            const QString& text,
            double sort_value,
            bool has_sort_value = true)
            : QTableWidgetItem(text) {
            setData(
                Qt::UserRole,
                sort_value);

            setData(
                Qt::UserRole + 1,
                has_sort_value);
        }

        bool operator<(
            const QTableWidgetItem& other) const override {
            const bool left_has_value =
                data(Qt::UserRole + 1).toBool();

            const bool right_has_value =
                other.data(
                    Qt::UserRole + 1).toBool();

            if (left_has_value != right_has_value) {
                // 升序时有值排在“—”前面。
                return left_has_value;
            }

            if (!left_has_value) {
                return text() < other.text();
            }

            return data(Qt::UserRole).toDouble() <
                other.data(Qt::UserRole).toDouble();
        }
    };

    struct AccuracySampleSelection {
        QVector<sampling::Sample> eligible_samples;
        int pending_count = 0;
        int invalid_ground_truth_count = 0;
        int quality_e_count = 0;
        int invalid_classified_label_count = 0;
    };

    QString FormatNumber(double value);

    QString SelectCsvExportPath(
        QWidget* parent,
        const QString& title,
        const QString& initial_path);

    QString FormatLocalDateTime(
        const QDateTime& date_time,
        const QString& invalid_text);

    bool ValidateGeneratedSamples(
        sampling::SamplingMethod expected_method,
        const QVector<sampling::Sample>& samples,
        QString* error_message);

    bool ValidateImportedSamples(
        const QVector<sampling::Sample>& samples,
        QString* error_message);

    QString FormatAccuracyMetric(double value);

    QString AccuracyClassDisplayText(
        const sampling::AccuracyReport& report,
        int class_id);

    QString FormatExtent(const sampling::MapExtent& extent);

    void SetTaskParseError(
        QString* error_message,
        const QString& message);

    bool IsSampleEligibleForAccuracy(
        const sampling::Sample& sample);

    AccuracySampleSelection SelectSamplesForAccuracy(
        const QVector<sampling::Sample>& samples);

    sampling::SamplingMethod ResolveSampleSetSamplingMethod(
        const QVector<sampling::Sample>& samples);

    bool HasAccuracyReportData(
        const sampling::AccuracyReport& report);

    bool ValidateAccuracyReport(
        const sampling::AccuracyReport& report,
        int expected_sample_count,
        QString* error_message);

    QJsonObject TaskStateToJson(
        const ValidationTaskState& state);

    bool TaskStateFromJson(
        const QJsonObject& root,
        ValidationTaskState* output,
        QString* error_message);

}  // namespace remote_sampling_validator_internal