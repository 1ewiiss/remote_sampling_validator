#ifndef SRC_CORE_CORE_TYPES_H_
#define SRC_CORE_CORE_TYPES_H_

#include <QDateTime>
#include <QMap>
#include <QString>
#include <QtGlobal>
#include <QVector>

namespace sampling {

/** @brief Sampling algorithms persisted by their stable string tokens. */
enum class SamplingMethod {
    kUnknown,  ///< Parse/factory sentinel; not a runnable algorithm.
    kSimpleRandom,
    kSystematic,
    kStratified,
    kCluster,
};

/** @brief Human-review state; only kPending is excluded from accuracy metrics. */
enum class ReviewStatus {
    kPending,  ///< Not yet eligible for accuracy calculation.
    kAccepted,
    kRejected,
    kUncertain,
};

/** @brief Ordered interpretation quality bands from strongest (A) to weakest (E). */
enum class QualityLevel {
    kA,
    kB,
    kC,
    kD,
    kE,
};

/** @brief Success flag and optional diagnostic returned by fallible core operations. */
struct OperationResult {
    bool ok = false;
    QString message;

    /**
     * @brief Creates a successful result.
     * @param message Optional diagnostic or user-facing summary.
     * @return A result with @c ok set to true and @p message preserved verbatim.
     * @thread_safety Reentrant; the function has no shared state.
     */
    static OperationResult Ok(const QString& message = QString());
    /**
     * @brief Creates a failed result.
     * @param message Diagnostic preserved verbatim for the caller.
     * @return A result with @c ok set to false.
     * @thread_safety Reentrant; the function has no shared state.
     */
    static OperationResult Fail(const QString& message);
};

/** @brief Source used to derive strata during stratified sampling. */
enum class StratificationSource {
    kClassificationMap,
    kExternalLayer,
};

/** @brief Rule used to divide a requested count among nonempty strata. */
enum class AllocationMethod {
    kProportional,
    kEqual,
};

/** @brief One preview row for a stratified allocation. */
struct StratumPlanRow {
    /** Stable raster-class token or external-layer attribute value. */
    QString stratum_id;
    /** Decimal count of valid candidate pixels represented by the stratum. */
    QString statistic;
    /** Number of samples allocated to this stratum. */
    int planned_sample_count = 0;
};

/**
 * @brief Unified UI/project settings consumed by SamplingFactory.
 *
 * Paths and field names are used only by the sampling method that owns them.
 * Spacing values are expressed in the classification raster and ROI CRS units;
 * they are not implicitly metres.
 */
struct SamplingParameters {
    /** Requested total for random/stratified sampling; must be positive. */
    int sample_count = 0;
    /** Seed providing reproducible method-specific ordering and choices. */
    quint32 random_seed = 0;
    /** Horizontal systematic spacing in shared raster/ROI CRS units. */
    double x_spacing = 0.0;
    /** Vertical systematic spacing in shared raster/ROI CRS units. */
    double y_spacing = 0.0;
    /** Requests deterministic seeded offsets instead of zero offsets. */
    bool use_random_start_offset = false;
    StratificationSource stratification_source =
        StratificationSource::kClassificationMap;
    /** External strata dataset path, used only for kExternalLayer. */
    QString stratification_layer_path;
    /** External strata ID attribute, used only for kExternalLayer. */
    QString stratification_field;
    AllocationMethod allocation_method = AllocationMethod::kProportional;
    /** Cluster polygon dataset path, used only for cluster sampling. */
    QString cluster_layer_path;
    /** Cluster ID attribute, used only for cluster sampling. */
    QString cluster_id_field;
    /** Required number of complete clusters; must be positive. */
    int cluster_count = 0;
    /** Required valid raster samples per selected cluster; must be positive. */
    int samples_per_cluster = 0;
};

/**
 * @brief A classified map location and its interpretation state.
 *
 * The x/y values use the shared classification-raster and study-area CRS units.
 * Labels below zero mean unavailable. Generated samples begin pending at quality
 * C until a reviewer supplies ground truth and evidence.
 */
struct Sample {
    int sample_id = 0;
    double x = 0.0;
    double y = 0.0;
    SamplingMethod sampling_method = SamplingMethod::kUnknown;
    int classified_label = -1;
    int ground_truth_label = -1;
    QString stratum_id;
    QString cluster_id;
    ReviewStatus review_status = ReviewStatus::kPending;
    int quality_score = 60;
    QualityLevel quality_level = QualityLevel::kC;
    bool is_very_confident = false;
    bool is_pure_location = false;
    bool has_clear_imagery = false;
    bool has_consistent_evidence = false;
    bool has_boundary_or_mixed_pixel = false;
    bool has_severe_issue = false;
    QString note;
};

/** @brief Audit record for one explicit review-state or label change. */
struct ReviewRecord {
    int sample_id = 0;
    int old_label = -1;
    int new_label = -1;
    ReviewStatus review_status = ReviewStatus::kPending;
    QualityLevel quality_level = QualityLevel::kC;
    QString reviewer;
    QDateTime review_time;
    QString note;
};

/**
 * @brief Confusion matrix, per-class accuracy, overall accuracy, and kappa.
 *
 * Matrix rows are ground-truth classes and columns are classified labels in
 * @c class_list order. Accuracy values and kappa are unitless ratios.
 */
struct AccuracyReport {
    QString task_name;
    QString raster_path;
    QString roi_path;
    SamplingMethod sampling_method = SamplingMethod::kUnknown;
    int total_samples = 0;
    int confirmed_samples = 0;
    QVector<int> class_list;
    QMap<int, QString> class_names;
    QVector<QVector<int>> confusion_matrix;
    QMap<int, double> user_accuracy;
    QMap<int, double> producer_accuracy;
    double overall_accuracy = 0.0;
    double kappa = 0.0;
    QDateTime generate_time;
};

/**
 * @brief Serializes a sampling method to its stable project/CSV token.
 * @param method Method to serialize.
 * @return One of simple_random, systematic, stratified, cluster, or unknown.
 * @thread_safety Reentrant; the function has no shared state.
 */
QString SamplingMethodToString(SamplingMethod method);
/**
 * @brief Parses an exact, case-sensitive sampling token.
 * @param text Project/CSV token.
 * @return The matching method, or SamplingMethod::kUnknown when unsupported.
 * @thread_safety Reentrant; the function has no shared state.
 */
SamplingMethod SamplingMethodFromString(const QString& text);
/**
 * @brief Serializes review status for compatible project and CSV storage.
 * @param status Status to serialize.
 * @return Accepted, Rejected, Uncertain, or Pending; unknown values map to Pending.
 * @thread_safety Reentrant; the function has no shared state.
 */
QString ReviewStatusToString(ReviewStatus status);
/**
 * @brief Parses an exact, case-sensitive review-status token.
 * @param text Project/CSV token.
 * @return The matching status, or ReviewStatus::kPending for unknown input.
 * @thread_safety Reentrant; the function has no shared state.
 */
ReviewStatus ReviewStatusFromString(const QString& text);
/**
 * @brief Serializes an A-E interpretation quality level.
 * @param level Level to serialize.
 * @return A, B, C, D, or E; unknown enum values map to C.
 * @thread_safety Reentrant; the function has no shared state.
 */
QString QualityLevelToString(QualityLevel level);
/**
 * @brief Parses an exact, case-sensitive A-E quality token.
 * @param text Project/CSV token.
 * @return The matching level, or QualityLevel::kC for unknown input.
 * @thread_safety Reentrant; the function has no shared state.
 */
QualityLevel QualityLevelFromString(const QString& text);

}  // namespace sampling

#endif  // SRC_CORE_CORE_TYPES_H_
