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

    /**
     * @brief Formats number for locale-aware user display.
     */
    QString FormatNumber(double value);

    /**
     * @brief Shows a Qt 5 save dialog and returns a normalized CSV path or an empty cancellation result.
     */
    QString SelectCsvExportPath(
        QWidget* parent,
        const QString& title,
        const QString& initial_path);

    /**
     * @brief Formats local date time for locale-aware user display.
     */
    QString FormatLocalDateTime(
        const QDateTime& date_time,
        const QString& invalid_text);

    /**
     * @brief Validates generated samples without publishing partial output on failure.
     */
    bool ValidateGeneratedSamples(
        sampling::SamplingMethod expected_method,
        const QVector<sampling::Sample>& samples,
        QString* error_message);

    /**
     * @brief Validates imported samples without publishing partial output on failure.
     */
    bool ValidateImportedSamples(
        const QVector<sampling::Sample>& samples,
        QString* error_message);

    /**
     * @brief Formats accuracy metric for locale-aware user display.
     */
    QString FormatAccuracyMetric(double value);

    /**
     * @brief Provides the accuracy class display text interface contract.
     */
    QString AccuracyClassDisplayText(
        const sampling::AccuracyReport& report,
        int class_id);

    /**
     * @brief Formats extent for locale-aware user display.
     */
    QString FormatExtent(const sampling::MapExtent& extent);

    /**
     * @brief Updates task parse error and its dependent state.
     */
    void SetTaskParseError(
        QString* error_message,
        const QString& message);

    /**
     * @brief Reports whether is sample eligible for accuracy is currently true.
     */
    bool IsSampleEligibleForAccuracy(
        const sampling::Sample& sample);

    /**
     * @brief Selects samples for accuracy and synchronizes dependent views.
     */
    AccuracySampleSelection SelectSamplesForAccuracy(
        const QVector<sampling::Sample>& samples);

    /**
     * @brief Rejects batch requests that would publish to the same path.
     * @param requests Immutable requests prepared by the batch UI.
     * @param error_message Receives a user-facing collision description.
     * @return True when every non-empty output path is unique after absolute
     *         path normalization and Windows case folding.
     */
    bool ValidateUniqueBatchOutputPaths(
        const QVector<sampling::BatchJobRequest>& requests,
        QString* error_message);

    /**
     * @brief Resolves sample set sampling method using the documented compatibility rules.
     */
    sampling::SamplingMethod ResolveSampleSetSamplingMethod(
        const QVector<sampling::Sample>& samples);

    /**
     * @brief Reports whether has accuracy report data is currently true.
     */
    bool HasAccuracyReportData(
        const sampling::AccuracyReport& report);

    /**
     * @brief Validates accuracy report without publishing partial output on failure.
     */
    bool ValidateAccuracyReport(
        const sampling::AccuracyReport& report,
        int expected_sample_count,
        QString* error_message);

    /**
     * @brief Provides the task state to json interface contract.
     */
    QJsonObject TaskStateToJson(
        const ValidationTaskState& state);

    /**
     * @brief Provides the task state from json interface contract.
     */
    bool TaskStateFromJson(
        const QJsonObject& root,
        ValidationTaskState* output,
        QString* error_message);

    // Applies the version 1-4 sample CRS compatibility rule after the
    // classification raster has supplied its authoritative CRS.
    /**
     * @brief Applies legacy sample crs migration after validating all required invariants.
     */
    bool ApplyLegacySampleCrsMigration(
        const QString& classification_crs,
        ValidationTaskState* state,
        QString* error_message);

}  // namespace remote_sampling_validator_internal
