#ifndef SRC_CORE_CORE_TYPES_H_
#define SRC_CORE_CORE_TYPES_H_

#include <QDateTime>
#include <QMap>
#include <QString>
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
    QualityLevel quality_level = QualityLevel::kC;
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

