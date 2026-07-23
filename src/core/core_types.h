#ifndef SRC_CORE_CORE_TYPES_H_
#define SRC_CORE_CORE_TYPES_H_

#include <QDateTime>
#include <QMap>
#include <QString>
#include <QtGlobal>
#include <QVector>

namespace sampling {

enum class SamplingMethod {
    kUnknown,
    kSimpleRandom,
    kSystematic,
    kStratified,
    kCluster,
};

enum class ReviewStatus {
    kPending,
    kAccepted,
    kRejected,
    kUncertain,
};

enum class QualityLevel {
    kA,
    kB,
    kC,
    kD,
    kE,
};

struct OperationResult {
    bool ok = false;
    QString message;

    static OperationResult Ok(const QString& message = QString());
    static OperationResult Fail(const QString& message);
};

enum class StratificationSource {
    kClassificationMap,
    kExternalLayer,
};

enum class AllocationMethod {
    kProportional,
    kEqual,
};

// B 返回给 A 的只读分层预览。
// A 只能显示，不能修改 planned_sample_count。
struct StratumPlanRow {
    QString stratum_id;
    QString statistic;
    int planned_sample_count = 0;
};

// A 负责采集和校验这些值，B 只读取，不修改界面控件。
struct SamplingParameters {
    // 简单随机和分层随机共用。
    int sample_count = 0;
    quint32 random_seed = 0;

    // 系统抽样。
    double x_spacing = 0.0;
    double y_spacing = 0.0;
    bool use_random_start_offset = false;

    // 分层随机抽样。
    StratificationSource stratification_source =
        StratificationSource::kClassificationMap;
    QString stratification_layer_path;
    QString stratification_field;
    AllocationMethod allocation_method =
        AllocationMethod::kProportional;

    // 整群抽样。
    QString cluster_layer_path;
    QString cluster_id_field;
    int cluster_count = 0;
    int samples_per_cluster = 0;
};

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

struct AccuracyReport {
    QString task_name;
    QString raster_path;
    QString roi_path;
    SamplingMethod sampling_method = SamplingMethod::kUnknown;
    int total_samples = 0;
    int confirmed_samples = 0;
    QVector<int> class_list;

    // 可选显示名称；缺失时 A 回退为类别编号。
    QMap<int, QString> class_names;

    QVector<QVector<int>> confusion_matrix;
    QMap<int, double> user_accuracy;
    QMap<int, double> producer_accuracy;
    double overall_accuracy = 0.0;
    double kappa = 0.0;
    QDateTime generate_time;
};

QString SamplingMethodToString(SamplingMethod method);
SamplingMethod SamplingMethodFromString(const QString& text);
QString ReviewStatusToString(ReviewStatus status);
ReviewStatus ReviewStatusFromString(const QString& text);
QString QualityLevelToString(QualityLevel level);
QualityLevel QualityLevelFromString(const QString& text);

}  // namespace sampling

#endif  // SRC_CORE_CORE_TYPES_H_

