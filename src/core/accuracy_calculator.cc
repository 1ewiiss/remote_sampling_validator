#include "accuracy_calculator.h"

#include <cmath>
#include <limits>
#include <set>
#include <utility>

#include <QMap>

namespace sampling {
namespace {

bool IsEligibleSample(const Sample& sample) {
    return sample.ground_truth_label >= 0
           && sample.review_status != ReviewStatus::kPending
           && sample.quality_level != QualityLevel::kE;
}

}  // namespace

OperationResult AccuracyCalculator::Calculate(
    const QVector<Sample>& samples,
    AccuracyReport* report) {
    if (report == nullptr) {
        return OperationResult::Fail("Accuracy report output is null");
    }

    std::set<int> classes;
    int confirmed_count = 0;
    for (const Sample& sample : samples) {
        if (!IsEligibleSample(sample)) {
            continue;
        }
        if (sample.classified_label < 0) {
            return OperationResult::Fail(
                QString("Confirmed sample %1 has an invalid classified label")
                    .arg(sample.sample_id));
        }
        classes.insert(sample.ground_truth_label);
        classes.insert(sample.classified_label);
        ++confirmed_count;
    }
    if (confirmed_count == 0) {
        return OperationResult::Fail(
            "No confirmed samples with valid ground-truth labels were found");
    }

    AccuracyReport next_report = *report;
    next_report.total_samples = samples.size();
    next_report.confirmed_samples = confirmed_count;
    next_report.class_list.clear();
    next_report.confusion_matrix.clear();
    next_report.user_accuracy.clear();
    next_report.producer_accuracy.clear();
    next_report.overall_accuracy = 0.0;
    next_report.kappa = 0.0;
    next_report.generate_time = QDateTime::currentDateTimeUtc();

    QMap<int, int> class_indexes;
    next_report.class_list.reserve(static_cast<int>(classes.size()));
    int class_index = 0;
    for (int class_label : classes) {
        next_report.class_list.push_back(class_label);
        class_indexes.insert(class_label, class_index++);
    }
    const int class_count = next_report.class_list.size();
    next_report.confusion_matrix = QVector<QVector<int>>(
        class_count, QVector<int>(class_count, 0));

    for (const Sample& sample : samples) {
        if (!IsEligibleSample(sample)) {
            continue;
        }
        const int row = class_indexes.value(sample.ground_truth_label);
        const int column = class_indexes.value(sample.classified_label);
        ++next_report.confusion_matrix[row][column];
    }

    QVector<long long> row_totals(class_count, 0);
    QVector<long long> column_totals(class_count, 0);
    long long diagonal_total = 0;
    for (int row = 0; row < class_count; ++row) {
        for (int column = 0; column < class_count; ++column) {
            const int count = next_report.confusion_matrix[row][column];
            row_totals[row] += count;
            column_totals[column] += count;
            if (row == column) {
                diagonal_total += count;
            }
        }
    }

    const long double sample_count = static_cast<long double>(confirmed_count);
    next_report.overall_accuracy =
        static_cast<double>(static_cast<long double>(diagonal_total) / sample_count);
    long double expected_numerator = 0.0L;
    for (int index = 0; index < class_count; ++index) {
        const int class_label = next_report.class_list[index];
        const int diagonal = next_report.confusion_matrix[index][index];
        const double user_accuracy = column_totals[index] == 0
                                         ? 0.0
                                         : static_cast<double>(diagonal)
                                               / static_cast<double>(column_totals[index]);
        const double producer_accuracy = row_totals[index] == 0
                                             ? 0.0
                                             : static_cast<double>(diagonal)
                                                   / static_cast<double>(row_totals[index]);
        next_report.user_accuracy.insert(class_label, user_accuracy);
        next_report.producer_accuracy.insert(class_label, producer_accuracy);
        expected_numerator += static_cast<long double>(row_totals[index])
                              * static_cast<long double>(column_totals[index]);
    }

    const long double expected_agreement =
        expected_numerator / (sample_count * sample_count);
    const long double denominator = 1.0L - expected_agreement;
    if (std::abs(denominator) > std::numeric_limits<long double>::epsilon()) {
        next_report.kappa = static_cast<double>(
            (static_cast<long double>(next_report.overall_accuracy)
             - expected_agreement)
            / denominator);
    }

    *report = std::move(next_report);
    return OperationResult::Ok("Accuracy metrics calculated successfully");
}

}  // namespace sampling
